#pragma once
// SPI byte record on the simulated SX1231 side (esphome#23170): MOSI and MISO per chip select window, consecutive
// identical windows folded into one entry with a repeat count. dump() prints them as "SP" lines for sx1231_spcmp.py.
#include <cstring>
#include "sxair.hpp"
#include "esphome/core/helpers.h"
#include "esphome/components/sx1231/sx1231.h"

namespace sp {
using namespace esphome;
static const char *const TAG = "sp";
static constexpr int MAXB = 72, MAXT = 160;
struct Tx {
  uint8_t n;
  uint16_t rep;
  uint8_t mosi[MAXB];
  uint8_t miso[MAXB];
};
struct Rec : sxair::Sx1231 {
  bool on{false};
  Tx cur{};
  Tx log[MAXT];
  uint16_t nlog{0};
  uint32_t total{0}, ovf{0}, longw{0};
  // TestPa1/TestPa2 writes, and their values when TX mode is written
  uint32_t pa_writes{0}, ntx{0};
  uint8_t tx_t1{0}, tx_t2{0};
  uint8_t reply_locked(uint16_t p) override {
    const uint8_t v = sxair::Sx1231::reply_locked(p);
    if (this->on && p < MAXB)
      this->cur.miso[p] = v;
    return v;
  }
  void byte_locked(uint16_t p, uint8_t v) override {
    if (this->on) {
      if (p < MAXB) {
        this->cur.mosi[p] = v;
        this->cur.n = p + 1;
      } else {
        this->longw++;
      }
    }
    sxair::Sx1231::byte_locked(p, v);
    if (p == 1 && (this->addr == (0x5A | 0x80) || this->addr == (0x5C | 0x80)))
      this->pa_writes++;
    if (p == 1 && this->addr == (0x01 | 0x80) && ((v >> 2) & 7) == 3) {
      this->ntx++;
      this->tx_t1 = this->reg[0x5A];
      this->tx_t2 = this->reg[0x5C];
    }
  }
  void begin_locked() override { this->cur.n = 0; }
  void end_locked() override {
    sxair::Sx1231::end_locked();
    if (!this->on || this->cur.n == 0)
      return;
    this->total++;
    if (this->nlog > 0) {
      Tx &l = this->log[this->nlog - 1];
      if (l.n == this->cur.n && memcmp(l.mosi, this->cur.mosi, l.n) == 0 && memcmp(l.miso, this->cur.miso, l.n) == 0) {
        l.rep++;
        return;
      }
    }
    if (this->nlog < MAXT) {
      this->log[this->nlog] = this->cur;
      this->log[this->nlog].rep = 1;
      this->nlog++;
    } else {
      this->ovf++;
    }
  }
  void start() {
    portENTER_CRITICAL(&sxair::MUX);
    this->nlog = 0;
    this->total = this->ovf = this->longw = 0;
    this->on = true;
    portEXIT_CRITICAL(&sxair::MUX);
  }
  void stop() {
    portENTER_CRITICAL(&sxair::MUX);
    this->on = false;
    portEXIT_CRITICAL(&sxair::MUX);
  }
};
static Rec MA, MB;
static sxair::PinSet PA, PB;
static sxair::Sx1231Rst RSTA, RSTB;
struct Ctx {
  sx1231::SX1231 *ra{}, *rb{};
} C;

inline void dump(Rec &m, const char *radio, int size, int from) {
  static char hm[2 * MAXB + 1], hs[2 * MAXB + 1];
  for (int i = 0; i < m.nlog; i++) {
    const Tx &t = m.log[i];
    format_hex_to(hm, t.mosi, t.n);
    format_hex_to(hs, t.miso, t.n);
    ESP_LOGI(TAG, "SP s=%d from=%c radio=%s i=%d rep=%u n=%u %s|%s", size, from ? 'B' : 'A', radio, i, t.rep, t.n, hm,
             hs);
  }
  ESP_LOGI(TAG, "SPSUM s=%d from=%c radio=%s windows=%u entries=%u ovf=%u longw=%u", size, from ? 'B' : 'A', radio,
           (unsigned) m.total, m.nlog, (unsigned) m.ovf, (unsigned) m.longw);
}
}  // namespace sp
