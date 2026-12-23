#pragma once
// Pulse counter bench driver: drives a pin mask with exact pulse bursts and continuous square waves from a timer,
// then logs counter deltas and rates. ESP32 (any variant, esp_timer) and ESP8266 (timer1).
// Output pins: jumpered to counted pins, or the counted pins themselves (input stays enabled, output switched on).
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <cmath>
#include <cstdio>
#ifdef USE_ESP32
#include <driver/gpio.h>
#include <esp_timer.h>
#include <esp_heap_caps.h>
#include <soc/gpio_reg.h>
#endif
#ifdef USE_ESP8266
#include <Arduino.h>
#endif

namespace pcdrv {
static const char *const TAG = "pcd";
static constexpr uint32_t FOREVER = 0xFFFFFFFF;
static volatile uint32_t edges_left = 0;
static volatile bool level = false;
static uint32_t mask = 0;

static inline void IRAM_ATTR set_hi() {
#ifdef USE_ESP32
  REG_WRITE(GPIO_OUT_W1TS_REG, mask);
#else
  GPOS = mask;
#endif
}
static inline void IRAM_ATTR set_lo() {
#ifdef USE_ESP32
  REG_WRITE(GPIO_OUT_W1TC_REG, mask);
#else
  GPOC = mask;
#endif
}
static void IRAM_ATTR tick() {
  if (edges_left == 0)
    return;
  level = !level;
  if (level)
    set_hi();
  else
    set_lo();
  if (edges_left != FOREVER)
    edges_left = edges_left - 1;
}

#ifdef USE_ESP32
static esp_timer_handle_t timer = nullptr;
static void timer_cb(void *) { tick(); }
#else
static void IRAM_ATTR t1isr() { tick(); }
#endif

// Output enable on each pin without touching its input or interrupt setup.
inline void add_pin(uint8_t pin) {
#ifdef USE_ESP32
  gpio_set_direction((gpio_num_t) pin, GPIO_MODE_INPUT_OUTPUT);
  gpio_set_level((gpio_num_t) pin, 0);
#else
  // Arduino's pinMode keeps the interrupt type bits of GPC(pin)
  pinMode(pin, OUTPUT);
  GPOC = 1u << pin;
#endif
  mask |= 1u << pin;
}

inline void timer_stop() {
#ifdef USE_ESP32
  if (timer != nullptr)
    esp_timer_stop(timer);
#else
  timer1_disable();
#endif
}

inline void start(uint32_t hz, uint32_t pulses) {
  timer_stop();
  level = false;
  set_lo();
  edges_left = pulses == 0 ? FOREVER : pulses * 2;
#ifdef USE_ESP32
  if (timer == nullptr) {
    esp_timer_create_args_t args{};
    args.callback = timer_cb;
    args.name = "pcd";
    esp_timer_create(&args, &timer);
  }
  esp_timer_start_periodic(timer, 500000u / hz);
#else
  timer1_isr_init();
  timer1_attachInterrupt(t1isr);
  timer1_enable(TIM_DIV16, TIM_EDGE, TIM_LOOP);
  timer1_write(5000000u / (2u * hz));
#endif
}

inline bool busy() { return edges_left != 0; }

// End a continuous run on a low level.
inline void stop() {
  edges_left = level ? 1 : 0;
  uint32_t t0 = (esphome::millis) ();
  while (edges_left != 0 && (esphome::millis) () - t0 < 200)
    (esphome::delay)(1);
  timer_stop();
  edges_left = 0;
  set_lo();
  level = false;
}

// Short pulses of width_us, period_us apart, driven inline.
inline void glitch(uint32_t n, uint32_t width_us, uint32_t period_us) {
  for (uint32_t i = 0; i < n; i++) {
    set_hi();
    (esphome::delayMicroseconds)(width_us);
    set_lo();
    (esphome::delayMicroseconds)(period_us - width_us);
    if ((i & 63) == 63)
      (esphome::yield)();
  }
}

inline uint32_t free_heap() {
#ifdef USE_ESP32
  return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
#else
  return ESP.getFreeHeap();
#endif
}

// Sequencer. totals: cumulative counters (pulse counter totals, hlw energy as CF pulses), rates: last published values.
static constexpr uint32_t FREQS[] = {10, 100, 1000, 4000};
static constexpr size_t NF = sizeof(FREQS) / sizeof(FREQS[0]);
static constexpr uint32_t QUIET_MS = 5000;
static constexpr uint32_t CONT_MS = 13000;
static constexpr uint32_t GLITCHES = 300;
static constexpr uint32_t ROUNDS = 2;
static constexpr size_t MAXN = 12;

enum State { ST_BOOT, ST_Q1, ST_BURST, ST_Q2, ST_CONT, ST_GQ1, ST_GQ2, ST_DONE };
static State st = ST_BOOT;
static uint32_t st_at = 0, fi = 0, round_no = 0;
static float snap[MAXN];

inline void log_vals(const char *label, const char *const *names, const float *v, const float *base, size_t n) {
  char buf[256];
  int p = 0;
  for (size_t i = 0; i < n && p < (int) sizeof(buf) - 32; i++) {
    float x = base ? v[i] - base[i] : v[i];
    p += snprintf(buf + p, sizeof(buf) - p, " %s=%.2f", names[i], x);
  }
  ESP_LOGI(TAG, "%s%s", label, buf);
}

inline void step(const char *const *tnames, const float *totals, size_t nt, const char *const *rnames,
                 const float *rates, size_t nr) {
  uint32_t now = (esphome::millis) ();
  uint32_t el = now - st_at;
  char label[64];
  switch (st) {
    case ST_BOOT:
      if (now < 8000)
        return;
      ESP_LOGI(TAG, "START heap=%u", (unsigned) free_heap());
      st = ST_Q1;
      st_at = now;
      return;
    case ST_Q1:
      if (el < QUIET_MS)
        return;
      for (size_t i = 0; i < nt; i++)
        snap[i] = totals[i];
      start(FREQS[fi], FREQS[fi] * 2);
      st = ST_BURST;
      st_at = now;
      return;
    case ST_BURST:
      if (busy())
        return;
      timer_stop();
      st = ST_Q2;
      st_at = now;
      return;
    case ST_Q2:
      if (el < QUIET_MS)
        return;
      snprintf(label, sizeof(label), "R%u BURST f=%u n=%u:", (unsigned) round_no, (unsigned) FREQS[fi],
               (unsigned) (FREQS[fi] * 2));
      log_vals(label, tnames, totals, snap, nt);
      start(FREQS[fi], 0);
      st = ST_CONT;
      st_at = now;
      return;
    case ST_CONT:
      if (el < CONT_MS)
        return;
      snprintf(label, sizeof(label), "R%u RATE f=%u exp=%u/min:", (unsigned) round_no, (unsigned) FREQS[fi],
               (unsigned) (FREQS[fi] * 60));
      log_vals(label, rnames, rates, nullptr, nr);
      stop();
      if (++fi < NF) {
        st = ST_Q1;
      } else {
        fi = 0;
        st = ST_GQ1;
      }
      st_at = now;
      return;
    case ST_GQ1:
      if (el < QUIET_MS)
        return;
      for (size_t i = 0; i < nt; i++)
        snap[i] = totals[i];
      glitch(GLITCHES, 2, 1000);
      st = ST_GQ2;
      st_at = (esphome::millis) ();
      return;
    case ST_GQ2:
      if (el < QUIET_MS)
        return;
      snprintf(label, sizeof(label), "R%u GLITCH n=%u width=2us:", (unsigned) round_no, (unsigned) GLITCHES);
      log_vals(label, tnames, totals, snap, nt);
      if (++round_no < ROUNDS) {
        st = ST_Q1;
      } else {
        ESP_LOGI(TAG, "DONE heap=%u", (unsigned) free_heap());
        st = ST_DONE;
      }
      st_at = now;
      return;
    case ST_DONE:
      return;
  }
}
}  // namespace pcdrv
