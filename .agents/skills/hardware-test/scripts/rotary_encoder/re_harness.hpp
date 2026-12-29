// Rotary encoder bench harness: drives quadrature A/B from output pins wired (or self-driven) to the
// encoder's pin_a/pin_b, and logs counter deltas and callback counts per case.
#pragma once
#include "esphome/components/rotary_encoder/rotary_encoder.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_ESP8266
#include <Arduino.h>
#include "esphome/components/esp8266/gpio.h"
#endif
#ifdef USE_ESP32
#include <driver/gpio.h>
#include <esp_system.h>
#endif

namespace reh {
using namespace esphome;
using namespace esphome::rotary_encoder;
static const char *const TAG = "reh";

#ifndef RE_DRV_A
#define RE_DRV_A 12
#endif
#ifndef RE_DRV_B
#define RE_DRV_B 13
#endif
// ESP8266 jumper check: the encoder pins the drive pins are wired to
#ifndef RE_SENSE_A
#define RE_SENSE_A 14
#endif
#ifndef RE_SENSE_B
#define RE_SENSE_B 4
#endif

enum Seq : uint8_t { CYC, FWDBACK, REVCONT, JITA, CLAMP };
static const char *const SEQ_NAMES[] = {"cyc", "fwdback", "revcont", "jitA", "clamp"};
struct Case {
  uint8_t res;  // 1, 2, 4
  Seq seq;
  int8_t dir;   // +1 CW, -1 CCW
  uint16_t n;   // cycles or steps
  uint32_t us;  // gap between steps
  int32_t mn, mx;
};

static const uint8_t GRAY[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};  // (A,B), CW = increasing index
static uint8_t pos = 0;
static uint32_t cw = 0, ccw = 0;  // the direction callbacks run on the main loop
static std::vector<Case> cases;
static int idx = -1;
static int32_t restore_target = 0;  // picked per run, so a value saved by an earlier run cannot pass
static uint8_t phase = 0;           // 0 run cases, 1 restore set, 2 rebooting, 3 done
static bool soft_boot = false;
static bool inited = false;

static void write_pin(uint8_t pin, bool v) {
#ifdef USE_ESP8266
  digitalWrite(pin, v);
#else
  gpio_set_level((gpio_num_t) pin, v);
#endif
}
static void wait_us(uint32_t us) {
  if (us >= 1000)
    delay(us / 1000);
  else if (us > 0)
    delayMicroseconds(us);
}
static void step(int8_t dir, uint32_t us) {
  uint8_t np = (pos + (dir > 0 ? 1 : 3)) & 3;
  if (GRAY[np][0] != GRAY[pos][0])
    write_pin(RE_DRV_A, GRAY[np][0]);
  else
    write_pin(RE_DRV_B, GRAY[np][1]);
  pos = np;
  wait_us(us);
}
static RotaryEncoderResolution res_enum(uint8_t r) {
  return r == 4 ? ROTARY_ENCODER_4_PULSES_PER_CYCLE
                : (r == 2 ? ROTARY_ENCODER_2_PULSES_PER_CYCLE : ROTARY_ENCODER_1_PULSE_PER_CYCLE);
}

static void build_cases() {
  const uint8_t resl[] = {1, 2, 4};
  for (uint8_t r : resl) {
    const uint16_t ns[] = {1, 5, 50};
    const uint32_t gaps[] = {5000, 2000, 1000};
    for (int i = 0; i < 3; i++) {
      cases.push_back({r, CYC, +1, ns[i], gaps[i], INT32_MIN, INT32_MAX});
      cases.push_back({r, CYC, -1, ns[i], gaps[i], INT32_MIN, INT32_MAX});
    }
    for (uint16_t k = 1; k <= 3; k++) {
      cases.push_back({r, FWDBACK, +1, k, 2000, INT32_MIN, INT32_MAX});
      cases.push_back({r, FWDBACK, -1, k, 2000, INT32_MIN, INT32_MAX});
    }
    // mid-cycle reversal: two steps one way, then back through a full cycle to rest
    cases.push_back({r, REVCONT, +1, 2, 2000, INT32_MIN, INT32_MAX});
    cases.push_back({r, REVCONT, -1, 2, 2000, INT32_MIN, INT32_MAX});
    cases.push_back({r, JITA, +1, 5, 2000, INT32_MIN, INT32_MAX});
    cases.push_back({r, CLAMP, +1, 10, 1000, -3, 3});
    cases.push_back({r, CLAMP, -1, 10, 1000, -3, 3});
    cases.push_back({r, CLAMP, +1, 10, 1000, 2, 7});  // min above zero: start clamps to 2
    // fast bursts
    for (int rep = 0; rep < 3; rep++) {
      cases.push_back({r, CYC, +1, 50, 50, INT32_MIN, INT32_MAX});
      cases.push_back({r, CYC, -1, 50, 50, INT32_MIN, INT32_MAX});
      cases.push_back({r, CYC, +1, 50, 0, INT32_MIN, INT32_MAX});
      cases.push_back({r, CYC, -1, 50, 0, INT32_MIN, INT32_MAX});
    }
  }
}

static void drive(const Case &c) {
  switch (c.seq) {
    case CYC:
    case CLAMP:
      for (uint32_t i = 0; i < (uint32_t) c.n * 4; i++)
        step(c.dir, c.us);
      break;
    case FWDBACK:
      for (int i = 0; i < c.n; i++)
        step(c.dir, c.us);
      for (int i = 0; i < c.n; i++)
        step(-c.dir, c.us);
      break;
    case REVCONT:  // n steps one way, then reverse through a full cycle and back to rest
      for (int i = 0; i < c.n; i++)
        step(c.dir, c.us);
      for (int i = 0; i < 4 + c.n; i++)
        step(-c.dir, c.us);
      break;
    case JITA:  // A bounces n times at rest
      for (int i = 0; i < c.n; i++) {
        step(+1, c.us);
        step(-1, c.us);
      }
      break;
  }
}

#ifdef USE_ESP8266
// One CW step through the GPIO set/clear registers (no Arduino call overhead).
static inline void fast_step() {
  uint8_t np = (pos + 1) & 3;
  bool a_changes = GRAY[np][0] != GRAY[pos][0];
  uint32_t bit = 1u << (a_changes ? RE_DRV_A : RE_DRV_B);
  if (GRAY[np][a_changes ? 0 : 1]) {
    GPOS = bit;
  } else {
    GPOC = bit;
  }
  pos = np;
}

// Cycle cost of gpio_intr on a private store, pins read back from the driven outputs. Interrupts off.
static void isr_bench(uint8_t r) {
  auto *pa = new ::esphome::esp8266::ESP8266GPIOPin();
  pa->set_pin(RE_DRV_A);
  pa->set_flags(gpio::FLAG_OUTPUT);
  auto *pb = new ::esphome::esp8266::ESP8266GPIOPin();
  pb->set_pin(RE_DRV_B);
  pb->set_flags(gpio::FLAG_OUTPUT);
  static RotaryEncoderSensorStore st{};
  st.pin_a = pa->to_isr();
  st.pin_b = pb->to_isr();
  st.resolution = res_enum(r);
  const uint32_t iters = 4000;
  uint32_t best_call = UINT32_MAX, best_base = UINT32_MAX;
  for (int rep = 0; rep < 5; rep++) {
    st.counter = 0;
    st.state = 0;
    st.first_read = true;
    st.rotation_events.fill(0);
    pos = 0;
    write_pin(RE_DRV_A, 0);
    write_pin(RE_DRV_B, 0);
    noInterrupts();
    uint32_t t0 = ESP.getCycleCount();
    for (uint32_t i = 0; i < iters; i++) {
      fast_step();
      RotaryEncoderSensorStore::gpio_intr(&st);
    }
    uint32_t t1 = ESP.getCycleCount();
    for (uint32_t i = 0; i < iters; i++) {
      fast_step();
      asm volatile("" ::: "memory");
    }
    uint32_t t2 = ESP.getCycleCount();
    interrupts();
    best_call = std::min(best_call, t1 - t0);
    best_base = std::min(best_base, t2 - t1);
    delay(5);
  }
  ESP_LOGI(TAG, "RE isrbench res=%u iters=%u loop_with_isr=%u loop_only=%u isr_cycles_x100=%u counter=%d", r, iters,
           best_call, best_base, (best_call - best_base) * 100 / iters, (int) st.counter);
}
#endif

static void finish_case(RotaryEncoderSensor *enc) {
  if (idx < 0 || idx >= (int) cases.size())
    return;
  const Case &c = cases[idx];
  ESP_LOGI(TAG, "RE case=%d res=%u seq=%s dir=%d n=%u us=%u min=%d max=%d value=%d cw=%u ccw=%u", idx, c.res,
           SEQ_NAMES[c.seq], c.dir, c.n, c.us, c.mn == INT32_MIN ? -999 : c.mn, c.mx == INT32_MAX ? 999 : c.mx,
           (int) enc->state, cw, ccw);
}

static void start_case(RotaryEncoderSensor *enc) {
  const Case &c = cases[idx];
  enc->set_resolution(res_enum(c.res));
  enc->set_min_value(c.mn);
  enc->set_max_value(c.mx);
  enc->set_value(std::clamp<int32_t>(0, c.mn, c.mx));
  cw = 0;
  ccw = 0;
  drive(c);
}

// Called from an interval (~400 ms).
static void tick(RotaryEncoderSensor *enc) {
  if (!inited) {
    inited = true;
#ifdef USE_ESP8266
    pinMode(RE_DRV_A, OUTPUT);
    pinMode(RE_DRV_B, OUTPUT);
    // first field of rst_info is the reason; 4 is REASON_SOFT_RESTART (user_interface.h clashes with the millis macro)
    soft_boot = *reinterpret_cast<const uint32_t *>(ESP.getResetInfoPtr()) == 4;
#else
    gpio_set_direction((gpio_num_t) RE_DRV_A, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_direction((gpio_num_t) RE_DRV_B, GPIO_MODE_INPUT_OUTPUT);
    soft_boot = esp_reset_reason() == ESP_RST_SW;
#endif
#ifdef USE_ESP8266
    {
      int lv[3][2];
      const uint8_t pat[3][2] = {{1, 0}, {0, 1}, {0, 0}};
      for (int i = 0; i < 3; i++) {
        write_pin(RE_DRV_A, pat[i][0]);
        write_pin(RE_DRV_B, pat[i][1]);
        delayMicroseconds(200);
        lv[i][0] = digitalRead(RE_SENSE_A);
        lv[i][1] = digitalRead(RE_SENSE_B);
      }
      ESP_LOGI(TAG, "RE jumper check A1B0->%d%d A0B1->%d%d A0B0->%d%d", lv[0][0], lv[0][1], lv[1][0], lv[1][1],
               lv[2][0], lv[2][1]);
    }
#endif
    write_pin(RE_DRV_A, 0);
    write_pin(RE_DRV_B, 0);
    enc->add_on_clockwise_callback([]() { cw++; });
    enc->add_on_anticlockwise_callback([]() { ccw++; });
    ESP_LOGI(TAG, "RE boot soft=%d value=%d has_state=%d", soft_boot, (int) enc->state, enc->has_state());
    if (soft_boot) {
      phase = 3;
      ESP_LOGI(TAG, "RE restored value=%d", (int) enc->state);
      return;
    }
    build_cases();
    return;
  }
  if (phase == 0) {
    finish_case(enc);
    idx++;
    if (idx < (int) cases.size()) {
      start_case(enc);
      return;
    }
#ifdef USE_ESP8266
    isr_bench(1);
    isr_bench(2);
    isr_bench(4);
#endif
    ESP_LOGI(TAG, "RE cases done n=%u", (unsigned) cases.size());
    enc->set_resolution(ROTARY_ENCODER_1_PULSE_PER_CYCLE);
    enc->set_min_value(INT32_MIN);
    enc->set_max_value(INT32_MAX);
    enc->set_value(0);
    restore_target = 30 + (int32_t) (random_uint32() % 40);
    for (int i = 0; i < restore_target * 4; i++)
      step(+1, 1000);
    phase = 1;
  } else if (phase == 1) {
    ESP_LOGI(TAG, "RE prereboot value=%d target=%d", (int) enc->state, (int) restore_target);
    phase = 2;
  } else if (phase == 2) {
    phase = 3;
    App.safe_reboot();
  }
}
}  // namespace reh
