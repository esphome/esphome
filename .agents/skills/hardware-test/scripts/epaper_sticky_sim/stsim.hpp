#pragma once
// Simulated reTerminal Sticky panel controller (SSD1677 = v1, SSD2677 = v2) on fake SPI/DC/RST pins.
// The busy line is a real pad driven from an esp_timer, so the driver reads it through its real InternalGPIOPin.
#include <cstdio>
#include <cstring>
#include <functional>
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "hal/gpio_ll.h"
#include "esphome/core/gpio.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/spi/spi.h"

namespace stsim {
static const char *const TAG = "stsim";

enum Mode : uint8_t { M_V1 = 1, M_V2 = 2, M_HIGH = 3, M_LOW = 4, M_FLOAT = 5, M_SLOW_V1 = 6, M_PULLUP_FLOAT = 7 };
inline const char *mode_name(uint8_t m) {
  switch (m) {
    case M_V1:
      return "v1(SSD1677)";
    case M_V2:
      return "v2(SSD2677)";
    case M_HIGH:
      return "stuck-high";
    case M_LOW:
      return "stuck-low";
    case M_FLOAT:
      return "floating";
    case M_SLOW_V1:
      return "v1-slow-busy-25ms";
    case M_PULLUP_FLOAT:
      return "floating+pullup";
  }
  return "?";
}

static portMUX_TYPE MUX = portMUX_INITIALIZER_UNLOCKED;

struct Model {
  uint8_t mode{M_V1};
  int gpio{-1};
  // busy state, us timestamps (guarded by MUX)
  bool in_reset{false};
  int64_t busy_until{0};
  // window decode (main loop only)
  bool sel{false}, mosi{false}, dc{true};
  uint8_t bit{0}, in{0};
  uint16_t win_pos{0};
  int first_cmd{-1};  // command byte of the current window, -1 if window started with data
  // current command group
  int g_cmd{-1};
  uint32_t g_n{0}, g_hash{2166136261u};
  uint8_t g_d[8];
  int64_t g_wait_us{-1};
  uint32_t seq{0};
  // counters
  uint32_t windows{0}, cmds{0}, violations{0}, busy_periods{0}, resets{0}, bytes{0};
  int64_t busy_total_us{0};
  int64_t last_busy_end{0};
  bool log_tx{true};
};
static Model M;
static bool R_ALL_DONE = false;

inline bool busy_locked(int64_t now) { return M.in_reset || now < M.busy_until; }

// physical level of the busy pad, -1 = not driven
inline int level_locked(int64_t now) {
  const bool b = busy_locked(now);
  switch (M.mode) {
    case M_V1:
    case M_SLOW_V1:
      return b ? 1 : 0;
    case M_V2:
      return b ? 0 : 1;
    case M_HIGH:
      return 1;
    case M_LOW:
      return 0;
    default:
      return -1;
  }
}

static void IRAM_ATTR tick(void *) {
  const int64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&MUX);
  const int lv = level_locked(now);
  // write the pad under the lock, so a stale idle level from the timer cannot land after a fresh set_busy()
  if (lv < 0) {
    // the busy pin's own setup clears the pull-up install() set, so mode 7 keeps restoring it
    if (M.mode == M_PULLUP_FLOAT)
      gpio_ll_pullup_en(&GPIO, M.gpio);
  } else {
    gpio_ll_set_level(&GPIO, (gpio_num_t) M.gpio, lv);
    gpio_ll_output_enable(&GPIO, (gpio_num_t) M.gpio);
  }
  portEXIT_CRITICAL(&MUX);
}

inline void drive_now() { tick(nullptr); }

inline void set_busy(int64_t from, uint32_t us) {
  portENTER_CRITICAL(&MUX);
  M.busy_until = from + us;
  portEXIT_CRITICAL(&MUX);
  M.busy_periods++;
  M.busy_total_us += us;
  M.last_busy_end = from + us;
  drive_now();
}

// busy time the chip shows after a command, by controller
inline uint32_t busy_us_for(uint8_t cmd) {
  if (M.mode == M_V1 || M.mode == M_SLOW_V1) {
    if (cmd == 0x20)
      return 300000;  // master activation (refresh)
    if (cmd == 0x12)
      return 5000;  // software reset
    return 0;
  }
  if (M.mode == M_V2) {
    switch (cmd) {
      case 0x04:
        return 40000;  // power on
      case 0x12:
        return 400000;  // display refresh
      case 0x02:
        return 30000;  // power off
      case 0xA5:
        return 20000;  // load waveform
    }
  }
  return 0;
}

inline void flush_group() {
  if (M.g_cmd < 0 && M.g_n == 0)
    return;
  if (M.log_tx) {
    char d[3 * 8 + 1];
    d[0] = 0;
    const uint32_t k = M.g_n < 8 ? M.g_n : 8;
    for (uint32_t i = 0; i != k; i++)
      snprintf(d + 3 * i, 4, "%02X.", M.g_d[i]);
    if (k)
      d[3 * k - 1] = 0;
    ESP_LOGI(TAG, "TX %u c=%02X n=%u h=%08X d=%s wait=%d", (unsigned) M.seq, M.g_cmd < 0 ? 0xEE : M.g_cmd,
             (unsigned) M.g_n, (unsigned) M.g_hash, d, (int) (M.g_wait_us < 0 ? -1 : M.g_wait_us / 1000));
  }
  M.seq++;
  M.g_cmd = -1;
  M.g_n = 0;
  M.g_hash = 2166136261u;
}

inline void on_byte(uint8_t v) {
  M.bytes++;
  if (!M.dc) {
    // command byte: new group
    flush_group();
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&MUX);
    const bool b = busy_locked(now);
    const int64_t left = M.busy_until - now;
    portEXIT_CRITICAL(&MUX);
    if (b && (M.mode == M_V1 || M.mode == M_V2 || M.mode == M_SLOW_V1)) {
      M.violations++;
      if (M.violations <= 5)
        ESP_LOGW(TAG, "VIOL cmd %02X sent while busy (%d us left)", v, (int) left);
    }
    M.g_cmd = v;
    M.g_wait_us = (M.last_busy_end != 0 && now >= M.last_busy_end) ? now - M.last_busy_end : -1;
    M.last_busy_end = 0;
    M.cmds++;
    if (M.win_pos == 0)
      M.first_cmd = v;
  } else {
    if (M.g_n < 8)
      M.g_d[M.g_n] = v;
    M.g_n++;
    M.g_hash = (M.g_hash ^ v) * 16777619u;
  }
  M.win_pos++;
}

class NopPin : public esphome::GPIOPin {
 public:
  void setup() override {}
  void pin_mode(esphome::gpio::Flags) override {}
  esphome::gpio::Flags get_flags() const override { return esphome::gpio::FLAG_NONE; }
  bool digital_read() override { return false; }
  void digital_write(bool) override {}
  size_t dump_summary(char *buffer, size_t len) const override { return snprintf(buffer, len, "sim"); }
};
class MosiPin : public NopPin {
 public:
  void digital_write(bool v) override { M.mosi = v; }
};
// MODE0: the bit-bang delegate reads MISO once per bit, right after setting MOSI
class MisoPin : public NopPin {
 public:
  bool digital_read() override {
    M.in = (M.in << 1) | (M.mosi ? 1 : 0);
    if (++M.bit == 8) {
      on_byte(M.in);
      M.bit = 0;
      M.in = 0;
    }
    return false;
  }
};
class CsPin : public NopPin {
 public:
  void digital_write(bool high) override {
    if (!high) {
      M.sel = true;
      M.bit = M.in = 0;
      M.win_pos = 0;
      M.first_cmd = -1;
      M.windows++;
    } else if (M.sel) {
      M.sel = false;
      if (M.first_cmd >= 0) {
        const uint32_t us = busy_us_for((uint8_t) M.first_cmd);
        if (us)
          set_busy(esp_timer_get_time(), us);
      }
    }
  }
};
class DcPin : public NopPin {
 public:
  void digital_write(bool v) override { M.dc = v; }
};
class RstPin : public NopPin {
 public:
  bool level{true};
  void digital_write(bool v) override {
    const int64_t now = esp_timer_get_time();
    if (!v) {
      if (level)
        M.resets++;
      portENTER_CRITICAL(&MUX);
      M.in_reset = true;
      portEXIT_CRITICAL(&MUX);
      drive_now();
    } else if (!level) {
      uint32_t us = 0;
      if (M.mode == M_V1)
        us = 1000;
      else if (M.mode == M_SLOW_V1)
        us = 25000;
      else if (M.mode == M_V2)
        us = 5500;
      portENTER_CRITICAL(&MUX);
      M.in_reset = false;
      M.busy_until = now + us;
      portEXIT_CRITICAL(&MUX);
      M.last_busy_end = now + us;
      drive_now();
    }
    level = v;
  }
};

static MosiPin MOSI_P;
static MisoPin MISO_P;
static NopPin CLK_P;
static CsPin CS_P;
static DcPin DC_P;
static RstPin RST_P;

// boot case selection survives esp_restart()
RTC_NOINIT_ATTR static uint32_t RTC_MAGIC;
RTC_NOINIT_ATTR static uint32_t RTC_IDX;

inline uint8_t pick_mode(const char *modes) {
  const esp_reset_reason_t r = esp_reset_reason();
  if (r != ESP_RST_SW || RTC_MAGIC != 0x5714C4u) {
    RTC_MAGIC = 0x5714C4u;
    RTC_IDX = 0;
  }
  const size_t n = strlen(modes);
  if (RTC_IDX >= n)
    return 0;
  return (uint8_t) (modes[RTC_IDX] - '0');
}

// on_boot priority 1001: before the SPI bus (1000) and the display (400)
template<typename B, typename D> inline void install(B *bus, D *disp, int busy_gpio, const char *modes) {
  M.mode = pick_mode(modes);
  M.gpio = busy_gpio;
  bus->set_clk(&CLK_P);
  bus->set_mosi(&MOSI_P);
  bus->set_miso(&MISO_P);
  disp->set_cs_pin(&CS_P);
  disp->set_dc_pin(&DC_P);
  disp->set_reset_pin(&RST_P);
  if (M.mode == 0) {
    M.mode = M_LOW;
    R_ALL_DONE = true;
  }
  ESP_LOGI(TAG, "CASE %u mode %u %s (reset reason %d)", (unsigned) RTC_IDX, M.mode, mode_name(M.mode),
           (int) esp_reset_reason());
  if (M.mode == M_PULLUP_FLOAT)
    gpio_pullup_en((gpio_num_t) busy_gpio);
  static esp_timer_handle_t t;
  esp_timer_create_args_t a{};
  a.callback = tick;
  a.name = "stsim";
  esp_timer_create(&a, &t);
  esp_timer_start_periodic(t, 200);
}

inline void next_case() {
  RTC_IDX++;
  esp_restart();
}

// ---------------------------------------------------------------- runner
struct Runner {
  std::function<void()> update, full;
  std::function<bool()> updating;
  std::function<bool()> idle_comp;  // component loop disabled
  std::function<int()> version;     // -1 if n/a
  const char *modes{""};
  int step{-1};
  int n_steps{6};
  bool disabled{false};
  uint32_t t0{0}, t_next{0};
  uint32_t fails{0};
  uint32_t cmds0{0};
  int counter{0};
  bool done{false};
  bool pending{false};
};
static Runner R;

inline void poll() {
  if (R_ALL_DONE) {
    static uint32_t last;
    if (esphome::millis() - last > 5000) {
      last = esphome::millis();
      ESP_LOGI(TAG, "ALLDONE");
    }
    return;
  }
  if (R.done || R.disabled)
    return;
  const uint32_t now = esphome::millis();
  if (R.step < 0) {
    if (now < 3000)
      return;
    R.step = 0;
    if (R.version)
      ESP_LOGI(TAG, "PICKED version %d busy_level_now=%d", R.version(), gpio_get_level((gpio_num_t) M.gpio));
  }
  if (R.pending) {
    portENTER_CRITICAL(&MUX);
    const bool chip_busy = busy_locked(esp_timer_get_time());
    portEXIT_CRITICAL(&MUX);
    if (R.updating() || chip_busy) {
      // past the driver's own 120 s busy timeout, so a stuck step is not blamed on the next one
      if (now - R.t0 > 130000) {
        ESP_LOGW(TAG, "STEP %d stuck", R.step);
        flush_group();
        R.fails++;
        R.pending = false;
        R.step++;
        R.t_next = now + 500;
      }
      return;
    }
    ESP_LOGI(TAG, "STEP %d done in %u ms (comp idle=%d) windows=%u cmds=%u busy_periods=%u viol=%u", R.step,
             (unsigned) (now - R.t0), R.idle_comp ? (int) R.idle_comp() : -1, (unsigned) M.windows, (unsigned) M.cmds,
             (unsigned) M.busy_periods, (unsigned) M.violations);
    // the driver abandons an update after 120 s busy and goes idle, so count that step as failed too
    if (now - R.t0 >= 120000)
      R.fails++;
    // a failed setup leaves the display a no-op; only step 3 (unchanged frame) may send nothing
    if (R.step != 3 && M.cmds == R.cmds0) {
      ESP_LOGW(TAG, "STEP %d sent no commands", R.step);
      R.fails++;
    }
    flush_group();
    R.pending = false;
    R.step++;
    R.t_next = now + 500;
    return;
  }
  if (now < R.t_next)
    return;
  if (R.step >= R.n_steps) {
    ESP_LOGI(TAG, "CASEDONE mode %u %s steps %d fails %u viol %u resets %u busy_periods %u busy_ms %u bytes %u tx %u",
             M.mode, mode_name(M.mode), R.n_steps, (unsigned) R.fails, (unsigned) M.violations, (unsigned) M.resets,
             (unsigned) M.busy_periods, (unsigned) (M.busy_total_us / 1000), (unsigned) M.bytes, (unsigned) M.seq);
    R.done = true;
    if (strlen(R.modes) > 1) {
      esphome::delay(300);
      next_case();
    }
    return;
  }
  // steps: 0 full (first), 1 partial new, 2 partial new, 3 same frame, 4 request full, 5 partial new
  if (R.step != 3)
    R.counter++;
  if (R.step == 4 && R.full)
    R.full();
  ESP_LOGI(TAG, "STEP %d start (counter %d)", R.step, R.counter);
  R.t0 = now;
  R.cmds0 = M.cmds;
  R.pending = true;
  R.update();
}
}  // namespace stsim
