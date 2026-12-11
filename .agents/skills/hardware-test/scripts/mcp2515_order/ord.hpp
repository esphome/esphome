// MCP2515 send order sender (esphome#23513) on the Pico: phases of bursts, single sends, streams and a soak, started
// by a 0x7F2 GO frame from node A. ordb.hpp on node B checks the order, orda.yaml on node A floods higher priority.
// Frames: data[0..1] seq (per phase, accepted frames only), [2] round, [3] index in burst, [4] phase.
// Control: 0x7F0 [flood frames per tick] to A; 0x7F1 [phase, 0 start | 1 end, seq lo, seq hi] to B.
#pragma once
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/canbus/canbus.h"

namespace ord {
using namespace esphome;
using esphome::micros;
using esphome::millis;
static const char *const TAG = "ord";

// calls the driver's send_message() directly (no send_frame_() log lines on refusals)
struct Acc : canbus::Canbus {
  static canbus::Error tx(canbus::Canbus *b, canbus::CanFrame *f) { return (b->*(&Acc::send_message))(f); }
};

enum Kind : uint8_t { BURST_RETRY, BURST_NORETRY, STREAM, SINGLE, SOAK };
struct Phase {
  const char *name;
  Kind kind;
  uint8_t flood;    // flood frames per A tick
  uint16_t rounds;  // ticks
  uint8_t n;        // frames per burst
  uint8_t ids;      // 0 same id 0x200, 1 descending ids 0x30F-i
};
static const Phase PHASES[] = {
    {"same3-idle", BURST_RETRY, 0, 300, 3, 0},      {"same3-busy", BURST_RETRY, 16, 300, 3, 0},
    {"same8-idle", BURST_RETRY, 0, 200, 8, 0},      {"same8-busy", BURST_RETRY, 16, 200, 8, 0},
    {"mix6-idle", BURST_RETRY, 0, 200, 6, 1},       {"mix6-busy", BURST_RETRY, 16, 200, 6, 1},
    {"nodrain4-idle", BURST_NORETRY, 0, 60, 4, 0},  {"nodrain5-idle", BURST_NORETRY, 0, 60, 5, 0},
    {"nodrain6-idle", BURST_NORETRY, 0, 60, 6, 0},  {"nodrain4-busy", BURST_NORETRY, 16, 60, 4, 0},
    {"nodrain6-busy", BURST_NORETRY, 16, 60, 6, 0}, {"nodrain8-busy", BURST_NORETRY, 16, 60, 8, 0},
    {"single-idle", SINGLE, 0, 300, 1, 0},          {"stream-idle", STREAM, 0, 3, 0, 0},
    {"stream-busy", STREAM, 16, 3, 0, 0},           {"soak", SOAK, 0, 40000, 3, 0},
};
static constexpr uint8_t N_PHASES = sizeof(PHASES) / sizeof(PHASES[0]);

static canbus::Canbus *bus = nullptr;
static uint8_t ph = 0, state = 0;  // state 0 pre, 1 run, 2 post, 3 done
static uint32_t t_state = 0, round_ = 0;
static uint16_t seq = 0;
static uint32_t acc = 0, refused = 0, giveup = 0, other = 0;
static uint32_t tsum[4], tcnt[4], tmax[4];  // accepted sends by index in burst (3 = index 3+)
static uint32_t rsum, rcnt, rmax;           // refused calls
static uint32_t stream_us = 0;
static uint8_t ctl_fail = 0;  // control frames this phase could not send
// pattern histogram for no-retry bursts
static char pat[8][12];
static uint16_t patn[8];
// receive check (0x321 from A)
static uint32_t rx_n = 0, rx_inv = 0, rx_gap = 0, rx_dup = 0;
static int32_t rx_last = -1;

template<typename P> static void on_rx(const P &x) {  // CanPayload, or std::vector on older trees
  if (x.size() < 2)
    return;
  int32_t s = x[0] | (x[1] << 8);
  rx_n++;
  if (rx_last >= 0) {
    int32_t d = (s - rx_last) & 0xFFFF;
    if (d == 0)
      rx_dup++;
    else if (d > 0x8000)
      rx_inv++;
    else if (d > 1)
      rx_gap += d - 1;
  }
  rx_last = s;
}

static bool ctl(uint32_t id, const uint8_t *d, uint8_t len) {
  canbus::CanFrame f{};
  f.can_id = id;
  f.can_data_length_code = len;
  memcpy(f.data, d, len);
  uint32_t t0 = millis();
  while (millis() - t0 < 200) {
    if (Acc::tx(bus, &f) == canbus::ERROR_OK)
      return true;
  }
  ESP_LOGW(TAG, "control 0x%03x not sent", (unsigned) id);
  return false;
}

// one attempt; returns the error, timing recorded
static canbus::Error send1(uint8_t i, bool retry) {
  const Phase &p = PHASES[ph];
  canbus::CanFrame f{};
  f.can_id = p.ids ? 0x30F - (i & 7) : 0x200;
  f.can_data_length_code = 8;
  f.data[0] = seq & 0xFF;
  f.data[1] = seq >> 8;
  f.data[2] = round_ & 0xFF;
  f.data[3] = i;
  f.data[4] = ph;
  f.data[5] = 0xA5;
  f.data[6] = 0x5A;
  f.data[7] = 0xFF;
  uint32_t t0 = millis();
  for (;;) {
    uint32_t a = micros();
    canbus::Error e = Acc::tx(bus, &f);
    uint32_t dt = micros() - a;
    if (e == canbus::ERROR_OK) {
      uint8_t k = i > 3 ? 3 : i;
      tsum[k] += dt;
      tcnt[k]++;
      if (dt > tmax[k])
        tmax[k] = dt;
      seq++;
      acc++;
      return e;
    }
    rsum += dt;
    rcnt++;
    if (dt > rmax)
      rmax = dt;
    if (e != canbus::ERROR_ALLTXBUSY) {
      other++;
      return e;
    }
    refused++;
    if (!retry)
      return e;
    if (millis() - t0 > 50) {
      giveup++;
      return e;
    }
  }
}

static void reset_counters() {
  seq = 0;
  acc = refused = giveup = other = 0;
  memset(tsum, 0, sizeof(tsum));
  memset(tcnt, 0, sizeof(tcnt));
  memset(tmax, 0, sizeof(tmax));
  rsum = rcnt = rmax = 0;
  stream_us = 0;
  ctl_fail = 0;
  memset(pat, 0, sizeof(pat));
  memset(patn, 0, sizeof(patn));
  round_ = 0;
}

static void status(const char *when) {
  auto s = bus->get_status();
  ESP_LOGI(TAG, "STATUS %s bus_off=%d tec=%u rec=%u rx=%u rx_inv=%u rx_gap=%u rx_dup=%u up=%us", when, s.bus_off,
           s.tx_error_counter, s.rx_error_counter, (unsigned) rx_n, (unsigned) rx_inv, (unsigned) rx_gap,
           (unsigned) rx_dup, (unsigned) (millis() / 1000));
}

static void report() {
  const Phase &p = PHASES[ph];
  auto avg = [](uint32_t s, uint32_t c) { return c ? (unsigned) ((s * 10 + c / 2) / c) : 0u; };  // tenths of us
  ESP_LOGI(TAG,
           "RESULT %s rounds=%u acc=%u refused=%u giveup=%u other=%u t0=%u/%u t1=%u/%u t2=%u/%u t3=%u/%u "
           "tref=%u/%u (avg/max, 0.1us/us) n=%u/%u/%u/%u/%u ctl_fail=%u",
           p.name, (unsigned) round_, (unsigned) acc, (unsigned) refused, (unsigned) giveup, (unsigned) other,
           avg(tsum[0], tcnt[0]), (unsigned) tmax[0], avg(tsum[1], tcnt[1]), (unsigned) tmax[1], avg(tsum[2], tcnt[2]),
           (unsigned) tmax[2], avg(tsum[3], tcnt[3]), (unsigned) tmax[3], avg(rsum, rcnt), (unsigned) rmax,
           (unsigned) tcnt[0], (unsigned) tcnt[1], (unsigned) tcnt[2], (unsigned) tcnt[3], (unsigned) rcnt,
           (unsigned) ctl_fail);
  if (p.kind == STREAM)
    ESP_LOGI(TAG, "THROUGHPUT %s acc=%u in %u us = %u frames/s, refused calls=%u", p.name, (unsigned) acc,
             (unsigned) stream_us, (unsigned) ((uint64_t) acc * 1000000ULL / (stream_us ? stream_us : 1)),
             (unsigned) refused);
  if (p.kind == BURST_NORETRY)
    for (int k = 0; k < 8 && patn[k]; k++)
      ESP_LOGI(TAG, "PATTERN %s %s x%u", p.name, pat[k], (unsigned) patn[k]);
}

static void go(canbus::Canbus *b) {
  bus = b;
  ph = 0;
  state = 0;
  t_state = 0;
  ESP_LOGI(TAG, "GO");
}

static void tick() {
  if (bus == nullptr || state == 3)
    return;
  const uint32_t now = millis();
  const Phase &p = PHASES[ph];
  if (state == 0) {
    if (t_state == 0) {
      t_state = now;
      reset_counters();
      uint8_t fl = p.flood;
      ctl_fail += !ctl(0x7F0, &fl, 1);
      uint8_t m[2] = {ph, 0};
      ctl_fail += !ctl(0x7F1, m, 2);
      ESP_LOGI(TAG, "PHASE %u %s start", ph, p.name);
      if (ph == 0)
        status("begin");
    } else if (now - t_state > 400) {
      state = 1;
      t_state = now;
    }
    return;
  }
  if (state == 1) {
    if (p.kind == BURST_RETRY || (p.kind == SOAK && round_ % 4 == 0)) {
      for (uint8_t i = 0; i < p.n; i++)
        send1(i, true);
    }
    if (p.kind == SOAK && round_ % 4000 == 0) {
      status("soak");
    } else if (p.kind == BURST_NORETRY) {
      char r[12] = {0};
      for (uint8_t i = 0; i < p.n && i < 11; i++) {
        canbus::Error e = send1(i, false);
        r[i] = e == canbus::ERROR_OK ? 'o' : e == canbus::ERROR_ALLTXBUSY ? 'B' : 'x';
      }
      for (int k = 0; k < 8; k++) {
        if (patn[k] == 0) {
          strcpy(pat[k], r);
          patn[k] = 1;
          break;
        }
        if (strcmp(pat[k], r) == 0) {
          patn[k]++;
          break;
        }
      }
    } else if (p.kind == SINGLE) {
      send1(0, true);
    } else if (p.kind == STREAM) {
      uint32_t a = micros();
      uint8_t i = 0;
      while (micros() - a < 1000000) {
        send1(1, true);  // index 1: a send with others waiting most of the time
        if ((++i & 63) == 0)
          App.feed_wdt();
      }
      stream_us += micros() - a;
    }
    if (++round_ >= p.rounds) {
      state = 2;
      t_state = millis();  // a STREAM round blocks for 1 s after now was read
      uint8_t fl = 0;
      ctl_fail += !ctl(0x7F0, &fl, 1);
    }
    return;
  }
  if (state == 2 && now - t_state > 400) {
    uint8_t m[4] = {ph, 1, (uint8_t) (seq & 0xFF), (uint8_t) (seq >> 8)};
    ctl_fail += !ctl(0x7F1, m, 4);
    report();
    if (p.kind == SOAK)
      status("soak-end");
    if (++ph >= N_PHASES) {
      state = 3;
      status("end");
      ESP_LOGI(TAG, "ALL DONE");
      return;
    }
    state = 0;
    t_state = 0;
  }
}
}  // namespace ord
