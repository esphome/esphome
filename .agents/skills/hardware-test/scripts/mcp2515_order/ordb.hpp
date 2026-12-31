// MCP2515 send order checker on node B: sequence bitmap per phase of the Pico's frames (see ord.hpp).
#pragma once
#include <cstring>
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/canbus/canbus.h"

namespace ordb {
using namespace esphome;
static const char *const TAG = "chk";
static uint8_t seen[8192];  // one bit per seq
static uint8_t phase = 0xFF;
static uint32_t n = 0, uniq = 0, dup = 0, inv = 0, gap = 0, bad_rounds = 0, wrong_phase = 0, first_seq = 0;
static int32_t last = -1, last_bad_round = -1, max_seq = -1;
static char ex[96];
static size_t exl = 0;

static void start(uint8_t p) {
  if (phase != 0xFF)
    ESP_LOGW(TAG, "CHK phase=%u unchecked: end not seen (n=%u uniq=%u)", phase, (unsigned) n, (unsigned) uniq);
  memset(seen, 0, sizeof(seen));
  phase = p;
  n = uniq = dup = inv = gap = bad_rounds = wrong_phase = first_seq = 0;
  last = last_bad_round = max_seq = -1;
  ex[0] = 0;
  exl = 0;
}

static void note(int32_t a, int32_t b) {
  if (exl < sizeof(ex) - 16)
    exl += snprintf(ex + exl, sizeof(ex) - exl, "%d>%d ", (int) a, (int) b);
}

template<typename P> static void on_data(const P &x) {  // CanPayload, or std::vector on older trees
  if (x.size() < 5 || phase == 0xFF)
    return;
  if (x[4] != phase) {
    wrong_phase++;
    return;
  }
  int32_t s = x[0] | (x[1] << 8);
  uint8_t r = x[2];
  n++;
  if (n == 1)
    first_seq = s;
  if (seen[s >> 3] & (1 << (s & 7))) {
    dup++;
  } else {
    seen[s >> 3] |= 1 << (s & 7);
    uniq++;
  }
  if (last >= 0) {
    if (s < last) {
      inv++;
      note(last, s);
      if (last_bad_round != r) {
        bad_rounds++;
        last_bad_round = r;
      }
    } else if (s > last + 1 && s > max_seq + 1) {
      gap++;
    }
  }
  if (s > max_seq)
    max_seq = s;
  last = s;
}

template<typename P> static void on_ctl(canbus::Canbus *bus, const P &x) {
  if (x.size() >= 2 && x[1] == 0) {
    start(x[0]);
    return;
  }
  if (x.size() >= 4 && x[1] == 1 && x[0] == phase) {
    uint32_t expected = x[2] | (x[3] << 8);
    auto st = bus->get_status();
    ESP_LOGI(TAG,
             "CHK phase=%u n=%u uniq=%u expected=%u missing=%d dup=%u out_of_order=%u bad_rounds=%u first=%u "
             "wrong_phase=%u tec=%u rec=%u bus_off=%d rx_missed=%u rx_overrun=%u ex=%s",
             phase, (unsigned) n, (unsigned) uniq, (unsigned) expected, (int) expected - (int) uniq, (unsigned) dup,
             (unsigned) inv, (unsigned) bad_rounds, (unsigned) first_seq, (unsigned) wrong_phase, st.tx_error_counter,
             st.rx_error_counter, st.bus_off, (unsigned) st.rx_missed_count, (unsigned) st.rx_overrun_count, ex);
    phase = 0xFF;
  } else if (x.size() >= 4 && x[1] == 1) {
    ESP_LOGW(TAG, "CHK phase=%u unchecked: start not seen (current %u)", x[0], phase);
  }
}
}  // namespace ordb
