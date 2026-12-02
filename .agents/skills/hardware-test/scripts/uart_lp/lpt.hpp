#pragma once
// LP/HP UART internal loopback harness for #22775. Every step is driven from an interval lambda:
//   lpt::step(id(lp), id(hp));
// The UART's loopback bit (conf0) is set after every settings load, so TX feeds RX inside the peripheral.
#include <algorithm>
#include <cmath>
#include <cinttypes>
#include <cstring>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/uart/uart_component_esp_idf.h"
#include "driver/uart.h"
#include "hal/uart_ll.h"
#include "esp_timer.h"
#include "soc/soc_caps.h"
#if SOC_UART_LP_NUM >= 1
#include "esp_clk_tree.h"
#endif

#ifndef LPT_THR_FIELD
#define LPT_THR_FIELD(h) (HAL_FORCE_READ_U32_REG_FIELD((h)->conf1, rxfifo_full_thrhd) >> UART_LL_REG_FIELD_BIT_SHIFT(h))
#endif

namespace lpt {
using esphome::uart::IDFUARTComponent;
static const char *const TAG = "lpt";

inline uart_port_t num(IDFUARTComponent *u) { return static_cast<uart_port_t>(u->get_hw_serial_number()); }
inline uart_dev_t *hw(IDFUARTComponent *u) { return UART_LL_GET_HW(num(u)); }
inline bool is_lp(IDFUARTComponent *u) {
#if SOC_UART_LP_NUM >= 1
  return num(u) >= SOC_UART_HP_NUM;
#else
  return false;
#endif
}
// Switching RX to the internal loop can clock in one glitch byte; let it land, then drop it
inline void loopback(IDFUARTComponent *u) {
  uart_ll_set_loop_back(hw(u), true);
  esphome::delay(5);
  u->flush_input();
}
inline uint32_t hw_thr(IDFUARTComponent *u) { return LPT_THR_FIELD(hw(u)); }

// Which clock feeds the LP UART, read back from the clock select register; HP UARTs report "hp"
inline const char *clk_name(IDFUARTComponent *u) {
  if (!is_lp(u))
    return "hp";
#if SOC_UART_LP_NUM >= 1
  soc_module_clk_t c;
  lp_uart_ll_get_sclk(hw(u), &c);
  static char buf[40];
  uint32_t f = 0;
  esp_clk_tree_src_get_freq_hz(c, ESP_CLK_TREE_SRC_FREQ_PRECISION_EXACT, &f);
  const char *n = "other";
  if (c == (soc_module_clk_t) LP_UART_SCLK_DEFAULT)
    n = "default(rc)";
#if defined(CONFIG_IDF_TARGET_ESP32C5) || defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32P4)
  if (c == (soc_module_clk_t) LP_UART_SCLK_XTAL_D2)
    n = "xtal_d2";
#endif
  snprintf(buf, sizeof(buf), "%s@%" PRIu32 "Hz", n, f);
  return buf;
#else
  return "none";
#endif
}

inline void state(IDFUARTComponent *u, const char *what) {
  uint32_t b = 0;
  esp_err_t e = u->is_failed() ? ESP_FAIL : uart_get_baudrate(num(u), &b);
  ESP_LOGI(TAG,
           "STATE %s uart%d lp=%d failed=%d set_baud=%" PRIu32 " reg_baud=%" PRIu32
           " (%s) thr_member=%u thr_reg=%" PRIu32 " clk=%s",
           what, (int) num(u), (int) is_lp(u), (int) u->is_failed(), u->get_baud_rate(), b, esp_err_to_name(e),
           (unsigned) u->get_rx_full_threshold(), u->is_failed() ? 0 : hw_thr(u), clk_name(u));
}

struct Tot {
  uint32_t frames = 0, ok = 0, bytes = 0, lost = 0, bad = 0, extra = 0;
};

static uint8_t TXB[1100], RXB[1100];

inline void fill(size_t len, uint8_t seed) {
  for (size_t i = 0; i < len; i++)
    TXB[i] = static_cast<uint8_t>(seed + i * 37 + (i >> 3));
  if (len > 2) {
    TXB[0] = 0x00;
    TXB[len - 1] = 0xFF;
  }
}

// Read up to len bytes until the line has been quiet for idle_ms after the expected airtime
inline size_t collect(IDFUARTComponent *u, size_t len, uint32_t baud) {
  uint32_t budget = len * 11 * 1000 / baud + 60;
  uint32_t start = esphome::millis();
  size_t got = 0;
  while (esphome::millis() - start < budget) {
    int av = u->available();
    if (av > 0) {
      size_t n = std::min(static_cast<size_t>(av), sizeof(RXB) - got);
      if (n == 0)
        break;
      u->read_array(RXB + got, n);
      got += n;
      if (got >= len) {
        esphome::delay(3);
        if (u->available() == 0)
          break;
      }
    } else {
      esphome::delay(1);
    }
  }
  return got;
}

inline void frame(IDFUARTComponent *u, uint32_t baud, size_t len, uint8_t seed, Tot &t) {
  fill(len, seed);
  u->flush_input();
  u->write_array(TXB, len);
  size_t got = collect(u, len, baud);
  t.frames++;
  t.bytes += len;
  size_t cmp = std::min(got, len);
  uint32_t bad = 0;
  for (size_t i = 0; i < cmp; i++)
    if (RXB[i] != TXB[i])
      bad++;
  if (got < len)
    t.lost += len - got;
  if (got > len)
    t.extra += got - len;
  t.bad += bad;
  if (got == len && bad == 0)
    t.ok++;
  else if (t.frames - t.ok <= 3)
    ESP_LOGW(TAG, "  frame len=%u got=%u bad=%" PRIu32 " first=%02X/%02X", (unsigned) len, (unsigned) got, bad,
             got ? RXB[0] : 0, TXB[0]);
  esphome::App.feed_wdt();
}

// Patterns: 20 x 5 B, 20 x 16 B, 10 x 17 B, 10 x 64 B, 5 x 256 B
inline void patterns(IDFUARTComponent *u, const char *label) {
  if (u->is_failed()) {
    ESP_LOGI(TAG, "PAT %s uart%d FAILED-COMPONENT skipped", label, (int) num(u));
    return;
  }
  uint32_t baud = u->get_baud_rate();
  Tot t;
  static const struct {
    uint16_t len, reps;
  } P[] = {{5, 20}, {16, 20}, {17, 10}, {64, 10}, {256, 5}};
  for (auto &p : P)
    for (uint16_t r = 0; r < p.reps; r++)
      frame(u, baud, p.len, static_cast<uint8_t>(r * 11 + p.len), t);
  ESP_LOGI(TAG,
           "PAT %s uart%d baud=%" PRIu32 " thr_reg=%" PRIu32 " frames=%" PRIu32 " ok=%" PRIu32 " bytes=%" PRIu32
           " lost=%" PRIu32 " bad=%" PRIu32 " extra=%" PRIu32 " %s",
           label, (int) num(u), baud, hw_thr(u), t.frames, t.ok, t.bytes, t.lost, t.bad, t.extra,
           (t.ok == t.frames) ? "PASS" : "FAIL");
}

// Time a long burst from the first byte into the FIFO to TX done; also check it arrived intact
inline void timing(IDFUARTComponent *u, const char *label, size_t n) {
  if (u->is_failed())
    return;
  uint32_t baud = u->get_baud_rate();
  fill(n, 0x5A);
  u->flush_input();
  int64_t t0 = esp_timer_get_time();
  u->write_array(TXB, n);
  uart_wait_tx_done(num(u), pdMS_TO_TICKS(10000));
  int64_t t1 = esp_timer_get_time();
  size_t got = collect(u, n, baud);
  uint32_t bad = 0;
  for (size_t i = 0; i < std::min(got, n); i++)
    if (RXB[i] != TXB[i])
      bad++;
  double us = static_cast<double>(t1 - t0);
  double meas = n * 10.0 * 1e6 / us;
  // intact data alone passes a wrong clock: loopback TX and RX share it
  const bool rate_ok = std::fabs(meas - baud) <= baud * 0.02;
  ESP_LOGI(TAG, "TIME %s uart%d baud=%" PRIu32 " n=%u us=%.0f measured=%.1f err=%+.2f%% got=%u bad=%" PRIu32 " %s",
           label, (int) num(u), baud, (unsigned) n, us, meas, (meas - baud) * 100.0 / baud, (unsigned) got, bad,
           (got == n && bad == 0 && rate_ok) ? "PASS" : "FAIL");
  esphome::App.feed_wdt();
}

// Change the baud with load_settings() (or apply_settings_live()), as a user lambda would.
// Returns false when the change did not take, so the caller does not test the old rate under the new label.
inline bool rebaud(IDFUARTComponent *u, uint32_t baud, bool live, const char *label) {
  if (u->is_failed()) {
    ESP_LOGI(TAG, "REBAUD %s skipped, component failed", label);
    return false;
  }
  esp_err_t e = ESP_OK;
  u->set_baud_rate(baud);
  u->set_rx_full_threshold_ms(10);
  if (live) {
    e = u->apply_settings_live();
    ESP_LOGI(TAG, "LIVE %s -> %" PRIu32 ": %s", label, baud, esp_err_to_name(e));
  } else {
    u->load_settings(false);
  }
  if (!u->is_failed())
    loopback(u);
  state(u, label);
  if (e == ESP_OK && !u->is_failed() && u->get_baud_rate() == baud)
    return true;
  ESP_LOGW(TAG, "REBAUD %s FAIL: now %" PRIu32 " baud, tests skipped", label, u->get_baud_rate());
  return false;
}

// Bypass the component's threshold cap: program a raw threshold through ESP-IDF, then send a burst
inline void raw_thr(IDFUARTComponent *u, uint32_t thr, size_t len, int reps) {
  if (u->is_failed())
    return;
  esp_err_t e = uart_set_rx_full_threshold(num(u), thr);
  Tot t;
  if (e == ESP_OK)
    for (int r = 0; r < reps; r++)
      frame(u, u->get_baud_rate(), len, static_cast<uint8_t>(r), t);
  ESP_LOGI(TAG,
           "RAW uart%d baud=%" PRIu32 " set_thr=%" PRIu32 " -> %s thr_reg=%" PRIu32 " len=%u frames=%" PRIu32
           " ok=%" PRIu32 " lost=%" PRIu32 " bad=%" PRIu32,
           (int) num(u), u->get_baud_rate(), thr, esp_err_to_name(e), hw_thr(u), (unsigned) len, t.frames, t.ok, t.lost,
           t.bad);
  uart_set_rx_full_threshold(num(u), u->get_rx_full_threshold());
}

inline void lambda_thr(IDFUARTComponent *u, size_t v, size_t len, int reps, const char *label) {
  if (u->is_failed())
    return;
  // the component caps the threshold 6 bytes below the FIFO; start from another value so an ignored set fails
  const size_t fifo = is_lp(u) ? SOC_LP_UART_FIFO_LEN : SOC_UART_FIFO_LEN;
  const size_t want = std::min(v, fifo - 6);
  u->set_rx_full_threshold(want == 1 ? 2 : 1);
  u->set_rx_full_threshold(v);
  Tot t;
  for (int r = 0; r < reps; r++)
    frame(u, u->get_baud_rate(), len, static_cast<uint8_t>(r + 3), t);
  const bool thr_ok = u->get_rx_full_threshold() == want && hw_thr(u) == want;
  ESP_LOGI(TAG,
           "LTHR %s uart%d baud=%" PRIu32 " set_rx_full_threshold(%u) member=%u thr_reg=%" PRIu32
           " len=%u frames=%" PRIu32 " ok=%" PRIu32 " lost=%" PRIu32 " bad=%" PRIu32 " want=%u %s",
           label, (int) num(u), u->get_baud_rate(), (unsigned) v, (unsigned) u->get_rx_full_threshold(), hw_thr(u),
           (unsigned) len, t.frames, t.ok, t.lost, t.bad, (unsigned) want,
           t.ok == t.frames && thr_ok ? "PASS" : "FAIL");
}

static int STEP = 0;

// One step per call; returns false when done
inline bool step(IDFUARTComponent *lp, IDFUARTComponent *hp) {
  int s = STEP++;
  switch (s) {
    case 0:
      if (!lp->is_failed())
        loopback(lp);
      if (!hp->is_failed())
        loopback(hp);
      state(lp, "boot-lp");
      state(hp, "boot-hp");
      return true;
    case 1:
      patterns(lp, "boot-lp");
      timing(lp, "boot-lp", 1024);
      return true;
    case 2:
      // Lambda above the cap on the LP UART
      lambda_thr(lp, 50, 64, 10, "lp-lambda50");
      lambda_thr(lp, 10, 64, 10, "lp-lambda10");
      return true;
    case 3:
      // Uncapped thresholds programmed straight through ESP-IDF, to show what the cap avoids
      raw_thr(lp, 15, 64, 10);
      raw_thr(lp, 16, 64, 10);
      raw_thr(lp, 20, 64, 10);
      return true;
    default:
      break;
  }
  static const struct {
    uint32_t baud;
    bool live;
  } SEQ[] = {{4800, false},   {9600, false},    {19200, false},   {115200, false},  {230400, false}, {460800, false},
             {921600, false}, {1000000, false}, {1500000, false}, {2000000, false}, {4883, false},   {4882, false},
             {4800, false},   {19200, false},   {4800, false},    {115200, false},  {4800, true},    {115200, true},
             {9600, true},    {4800, true},     {2400, true},     {115200, false}};
  constexpr int NSEQ = sizeof(SEQ) / sizeof(SEQ[0]);
  int i = s - 4;
  if (i < NSEQ) {
    char label[24];
    snprintf(label, sizeof(label), "lp-%s%" PRIu32, SEQ[i].live ? "live" : "load", SEQ[i].baud);
    if (!rebaud(lp, SEQ[i].baud, SEQ[i].live, label))
      return true;
    patterns(lp, label);
    if (SEQ[i].baud <= 19200 || SEQ[i].baud >= 921600)
      timing(lp, label, SEQ[i].baud < 9000 ? 512 : 1024);
    return true;
  }
  i -= NSEQ;
  switch (i) {
    case 0:
      patterns(hp, "boot-hp");
      timing(hp, "boot-hp", 1024);
      return true;
    case 1:
      if (rebaud(hp, 921600, false, "hp-load921600"))
        patterns(hp, "hp-load921600");
      return true;
    case 2:
      if (rebaud(hp, 9600, false, "hp-load9600")) {
        patterns(hp, "hp-load9600");
        timing(hp, "hp-load9600", 512);
      }
      return true;
    case 3:
      if (!rebaud(hp, 115200, false, "hp-load115200"))
        return true;
      lambda_thr(hp, 200, 256, 5, "hp-lambda200");
      lambda_thr(hp, 120, 256, 5, "hp-lambda120");
      return true;
    case 4:
      ESP_LOGI(TAG, "DONE");
      return false;
    default:
      return false;
  }
}

}  // namespace lpt
