#pragma once
// Fake DRV2605L on one ESP32-S3 (esphome#24078): ESPHome's I2C master (port 0) talks over jumper wires to an ESP-IDF
// I2C slave on port 1 (DRVFAKE_SCL, DRVFAKE_SDA) that models the DRV2605L register map. EN is read on DRVFAKE_EN
// (jumpered to the master's enable_pin). Every transaction goes into a ring that flush() logs.
// Phases (RTC_NOINIT, advanced by next_phase()) change the device id and the calibration outcome.
#include <cstdint>
#include <cstring>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "driver/i2c_slave.h"
#include "hal/i2c_ll.h"
#include "soc/i2c_struct.h"
#include "driver/gpio.h"
#include "soc/gpio_reg.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"

#ifndef DRVFAKE_SCL
#define DRVFAKE_SCL 4
#endif
#ifndef DRVFAKE_SDA
#define DRVFAKE_SDA 5
#endif
#ifndef DRVFAKE_EN
#define DRVFAKE_EN 7
#endif

// NOLINTBEGIN: bench-only fake chip with ISR state in globals
namespace drvfake {
static const char *const TAG = "drvfake";
static constexpr int S_SCL = DRVFAKE_SCL, S_SDA = DRVFAKE_SDA, EN_IN = DRVFAKE_EN;
static constexpr uint8_t ADDR = 0x5A;

enum Phase : uint32_t {
  PH_NORMAL = 0,   // id 7, calibration ok, full scenario + soak
  PH_ID3_CALFAIL,  // id 3 (DRV2605), calibration ends with DIAG_RESULT set
  PH_ID4,          // id 4 (DRV2604): setup must fail
  PH_NOACK,        // no slave: setup must fail
  PH_CALSTUCK,     // GO never clears during calibration: timeout path
  PH_FINAL,        // id 7, normal, idle
};
static RTC_NOINIT_ATTR uint32_t RTC_MAGIC;
static RTC_NOINIT_ATTR uint32_t RTC_PHASE;
static RTC_NOINIT_ATTR uint32_t RTC_CRASHES;
static uint32_t PHASE = 0;
static uint32_t CRASHES = 0;  // panic, watchdog or brownout resets since the run started

static const uint8_t RESET_REGS[0x23] = {0xE0, 0x40, 0x00, 0x01, 0x01, 0,    0,    0,    0,    0,    0,    0,
                                         0x00, 0,    0,    0,    0,    0x05, 0x19, 0xFF, 0x19, 0xFF, 0x3E, 0x8C,
                                         0x0C, 0x6C, 0x36, 0x93, 0xF5, 0xA0, 0x20, 0x80, 0x33, 0x00, 0x00};
static DRAM_ATTR volatile uint8_t regs[0x23];
static DRAM_ATTR volatile uint8_t ptr = 0;
static uint8_t dev_id = 7;

// GO state
enum Run : uint8_t { RUN_NONE, RUN_PLAY, RUN_CAL };
static DRAM_ATTR volatile uint8_t run = RUN_NONE;
static DRAM_ATTR volatile int64_t run_end = 0, run_start = 0;
static DRAM_ATTR volatile uint32_t modeled_ms = 0;

// event ring
struct Ev {
  int64_t t;
  uint8_t kind;  // 'W' write, 'R' read, 'E' EN edge, 'D' run done, 'X' standby while GO, 'G' GO in standby
  uint8_t reg;
  uint8_t n;
  uint8_t en;
  uint8_t d[9];
};
static constexpr uint32_t RING = 512;
static DRAM_ATTR Ev ring[RING];
static DRAM_ATTR volatile uint32_t r_head = 0, r_tail = 0, r_drop = 0;
static DRAM_ATTR volatile uint32_t go_reads = 0, n_w = 0, n_r = 0, en_low_access = 0;
static i2c_slave_dev_handle_t slave = nullptr;
static int64_t en_rise = -1, first_access = -1;

static IRAM_ATTR uint8_t en_level() { return (REG_READ(GPIO_IN_REG) >> EN_IN) & 1; }

static IRAM_ATTR Ev *push(uint8_t kind) {
  uint32_t h = r_head;
  if (h - r_tail >= RING) {
    r_drop = r_drop + 1;
    return nullptr;
  }
  Ev *e = &ring[h % RING];
  e->t = esp_timer_get_time();
  e->kind = kind;
  e->n = 0;
  e->en = en_level();
  return e;
}
static IRAM_ATTR void commit() { r_head = r_head + 1; }

static IRAM_ATTR uint32_t effect_ms(uint8_t effect) { return 60 + 2 * effect; }

static IRAM_ATTR void start_go(int64_t now) {
  uint8_t mode = regs[0x01];
  if (mode & 0x40) {
    Ev *e = push('G');
    if (e) {
      e->reg = mode;
      commit();
    }
    regs[0x0C] = 0;  // the chip does nothing in standby
    return;
  }
  run_start = now;
  if ((mode & 0x07) == 7) {
    run = RUN_CAL;
    modeled_ms = 1000;
  } else {
    run = RUN_PLAY;
    uint32_t ms = 0;
    for (int i = 0; i < 8; i++) {
      uint8_t v = regs[0x04 + i];
      if (v == 0)
        break;
      ms += (v & 0x80) ? (v & 0x7F) * 10 : effect_ms(v);
    }
    modeled_ms = ms;
  }
  run_end = now + (int64_t) modeled_ms * 1000;
}

static IRAM_ATTR void write_reg(uint8_t r, uint8_t v, int64_t now) {
  if (r >= sizeof(regs))
    return;
  switch (r) {
    case 0x00:
    case 0x21:
    case 0x22:
      return;  // read only
    case 0x01:
      if (v & 0x80) {
        for (size_t i = 0; i < sizeof(regs); i++)
          regs[i] = RESET_REGS[i];
        regs[0] = (dev_id << 5);
        run = RUN_NONE;
        return;
      }
      if ((v & 0x40) && regs[0x0C]) {
        Ev *e = push('X');
        if (e) {
          e->reg = v;
          commit();
        }
      }
      regs[0x01] = v & 0x47;
      return;
    case 0x0C:
      if (v & 1) {
        regs[0x0C] = 1;
        start_go(now);
      } else {
        regs[0x0C] = 0;
        run = RUN_NONE;
      }
      return;
    default:
      regs[r] = v;
  }
}

static IRAM_ATTR bool on_receive(i2c_slave_dev_handle_t, const i2c_slave_rx_done_event_data_t *ed, void *) {
  if (ed->length == 0)
    return false;
  int64_t now = esp_timer_get_time();
  ptr = ed->buffer[0];
  Ev *e = push('W');
  if (e) {
    e->reg = ptr;
    e->n = ed->length - 1 > 9 ? 9 : ed->length - 1;
    for (int i = 0; i < e->n; i++)
      e->d[i] = ed->buffer[1 + i];
    if (!e->en)
      en_low_access = en_low_access + 1;
    commit();
  }
  n_w = n_w + 1;
  for (uint32_t i = 1; i < ed->length; i++)
    write_reg(ptr++, ed->buffer[i], now);
  return false;
}

// Answers in the ISR: load the byte at the pointer into the TX FIFO, then release the address-match stretch.
static IRAM_ATTR bool on_request(i2c_slave_dev_handle_t, const i2c_slave_request_event_data_t *, void *) {
  uint8_t r = ptr;
  uint8_t v = r < sizeof(regs) ? regs[r] : 0;
  i2c_ll_txfifo_rst(&I2C1);
  i2c_ll_write_txfifo(&I2C1, &v, 1);
  i2c_ll_slave_clear_stretch(&I2C1);
  if (r == 0x00)
    regs[0] = regs[0] & ~0x08;  // DIAG_RESULT clears on read
  if (r == 0x0C)
    go_reads = go_reads + 1;
  n_r = n_r + 1;
  Ev *e = push('R');
  if (e) {
    e->reg = r;
    e->n = 1;
    e->d[0] = v;
    if (!e->en)
      en_low_access = en_low_access + 1;
    commit();
  }
  ptr = r + 1;
  return false;
}

static uint8_t last_en = 0;
static void tick_1ms(void *) {
  uint8_t en = en_level();
  int64_t now = esp_timer_get_time();
  if (en != last_en) {
    last_en = en;
    if (en && en_rise < 0)
      en_rise = now;
    Ev *e = push('E');
    if (e) {
      e->reg = en;
      commit();
    }
  }
  if (run != RUN_NONE && regs[0x0C] && now >= run_end) {
    if (run == RUN_CAL && PHASE == PH_CALSTUCK)
      return;
    uint8_t kind = run;
    if (kind == RUN_CAL) {
      if (PHASE == PH_ID3_CALFAIL) {
        regs[0x00] |= 0x08;
      } else {
        regs[0x18] = 0x0D;
        regs[0x19] = 0x8A;
        regs[0x1A] = (regs[0x1A] & ~0x03) | 0x02;
      }
    }
    regs[0x0C] = 0;
    run = RUN_NONE;
    Ev *e = push('D');
    if (e) {
      e->reg = kind;
      e->n = 4;
      memcpy(e->d, (const void *) &modeled_ms, 4);
      commit();
    }
  }
}

static void install() {
  esp_reset_reason_t why = esp_reset_reason();
  bool crash = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT ||
               why == ESP_RST_BROWNOUT;
  if (RTC_MAGIC == 0xD2605A5A && crash) {
    RTC_CRASHES = RTC_CRASHES + 1;
    ESP_LOGE(TAG, "FAIL unexpected reset (reason %d) during phase %u; skipping to the final phase", (int) why,
             (unsigned) RTC_PHASE);
    RTC_PHASE = PH_FINAL;
  } else if (RTC_MAGIC != 0xD2605A5A || why != ESP_RST_SW) {
    RTC_MAGIC = 0xD2605A5A;
    RTC_PHASE = 0;
    RTC_CRASHES = 0;
  }
  PHASE = RTC_PHASE;
  CRASHES = RTC_CRASHES;
  dev_id = PHASE == PH_ID3_CALFAIL ? 3 : PHASE == PH_ID4 ? 4 : 7;
  for (size_t i = 0; i < sizeof(regs); i++)
    regs[i] = RESET_REGS[i];
  regs[0] = dev_id << 5;
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << EN_IN;
  io.mode = GPIO_MODE_INPUT;
  io.pull_down_en = GPIO_PULLDOWN_ENABLE;
  gpio_config(&io);
  last_en = en_level();
  ESP_LOGI(TAG, "PHASE %u dev_id %u EN at install %u", (unsigned) PHASE, dev_id, last_en);
  if (PHASE != PH_NOACK) {
    i2c_slave_config_t c = {};
    c.i2c_port = 1;
    c.sda_io_num = (gpio_num_t) S_SDA;
    c.scl_io_num = (gpio_num_t) S_SCL;
    c.clk_source = I2C_CLK_SRC_DEFAULT;
    c.send_buf_depth = 64;
    c.receive_buf_depth = 64;
    c.slave_addr = ADDR;
    c.addr_bit_len = I2C_ADDR_BIT_LEN_7;
    c.flags.enable_internal_pullup = 1;
    esp_err_t err = i2c_new_slave_device(&c, &slave);
    i2c_slave_event_callbacks_t cbs = {};
    cbs.on_request = on_request;
    cbs.on_receive = on_receive;
    esp_err_t err2 = err == ESP_OK ? i2c_slave_register_event_callbacks(slave, &cbs, nullptr) : ESP_FAIL;
    ESP_LOGI(TAG, "slave 0x%02X on port 1 SCL %d SDA %d: %s / %s", ADDR, S_SCL, S_SDA, esp_err_to_name(err),
             esp_err_to_name(err2));
  } else {
    ESP_LOGI(TAG, "no slave installed (no ACK phase)");
  }
  static esp_timer_handle_t th;
  esp_timer_create_args_t ta = {};
  ta.callback = tick_1ms;
  ta.name = "drvfake";
  esp_timer_create(&ta, &th);
  esp_timer_start_periodic(th, 1000);
}

static void flush() {
  char buf[64];
  while (r_tail != r_head) {
    Ev &e = ring[r_tail % RING];
    double ms = e.t / 1000.0;
    switch (e.kind) {
      case 'W': {
        if (first_access < 0)
          first_access = e.t;
        int p = 0;
        buf[0] = 0;
        for (int i = 0; i < e.n; i++)
          p += snprintf(buf + p, sizeof(buf) - p, " %02X", e.d[i]);
        ESP_LOGI(TAG, "%10.3f W %02X:%s%s en=%u", ms, e.reg, buf, e.n == 0 ? " (ptr)" : "", e.en);
        break;
      }
      case 'R':
        if (first_access < 0)
          first_access = e.t;
        if (e.reg == 0x0C && e.d[0] == 1)
          ESP_LOGV(TAG, "%10.3f R %02X = %02X en=%u", ms, e.reg, e.d[0], e.en);
        else
          ESP_LOGI(TAG, "%10.3f R %02X = %02X en=%u", ms, e.reg, e.d[0], e.en);
        break;
      case 'E':
        ESP_LOGI(TAG, "%10.3f EN -> %u", ms, e.reg);
        break;
      case 'D': {
        uint32_t m;
        memcpy(&m, e.d, 4);
        ESP_LOGI(TAG, "%10.3f DONE %s modeled %u ms (GO cleared)", ms, e.reg == RUN_CAL ? "CALIBRATION" : "PLAY",
                 (unsigned) m);
        break;
      }
      case 'X':
        ESP_LOGW(TAG, "%10.3f STANDBY written while GO=1 (mode 0x%02X)", ms, e.reg);
        break;
      case 'G':
        ESP_LOGW(TAG, "%10.3f GO written in STANDBY (mode 0x%02X), ignored", ms, e.reg);
        break;
    }
    r_tail = r_tail + 1;
  }
  if (r_drop) {
    ESP_LOGW(TAG, "ring dropped %u", (unsigned) r_drop);
    r_drop = 0;
  }
}

static void stats(const char *what) {
  ESP_LOGI(TAG,
           "STATS %s phase=%u writes=%u reads=%u go_reads=%u en_low_access=%u en_rise=%.3f first_access=%.3f "
           "heap=%u minheap=%u regs MODE=%02X LIB=%02X RATED=%02X OD=%02X FB=%02X CTRL1=%02X GO=%02X",
           what, (unsigned) PHASE, (unsigned) n_w, (unsigned) n_r, (unsigned) go_reads, (unsigned) en_low_access,
           en_rise / 1000.0, first_access / 1000.0, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned) heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), regs[1], regs[3], regs[0x16], regs[0x17],
           regs[0x1A], regs[0x1B], regs[0x0C]);
}

static uint32_t go_reads_now() { return go_reads; }

static void next_phase() {
  flush();
  stats("end-of-phase");
  RTC_PHASE = PHASE + 1;
  ESP_LOGI(TAG, "NEXT PHASE %u -> reboot", (unsigned) RTC_PHASE);
  esphome::delay(200);
  esp_restart();
}
}  // namespace drvfake
// NOLINTEND
