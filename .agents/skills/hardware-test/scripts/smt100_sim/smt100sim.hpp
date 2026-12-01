#pragma once
// SMT100 soil sensor model on a virtual_uart (esphome#23336). The driver's writes arrive through on_tx (feed); each
// "GetAllMeasurements!\r" is request n, answered per CASES[n-1] (GOOD after the case list). poll() runs from a 5 ms
// interval: it injects due bytes, samples the component's loop state and warning flag, and logs SIM lines.
// Answer n is "<10000+n>,17.<n%100>,30.59,22.945,5.10\r\n", so a published counts value names the answer it came from.
#include <cstdio>
#include <span>
#include <string>
#include <vector>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace smt100sim {
using esphome::millis;  // codegen #defines millis(); do not qualify it

enum Mode : uint8_t { GOOD, NONE, LATE, TEXT, FOUR, SIX, CUT, TAIL, NOISE_IDLE, LATE_NEXT };
static const char *const MODE_NAMES[] = {"good", "none", "late1200", "text",       "four",
                                         "six",  "cut",  "tail",     "noise_idle", "late_next"};
static constexpr Mode CASES[] = {GOOD, GOOD, NONE, GOOD, LATE, GOOD,       TEXT, GOOD,      FOUR, GOOD, SIX,
                                 GOOD, CUT,  GOOD, TAIL, GOOD, NOISE_IDLE, GOOD, LATE_NEXT, GOOD, GOOD, GOOD};
static constexpr uint32_t NCASES = sizeof(CASES) / sizeof(CASES[0]);
static constexpr uint32_t ANSWER_MS = 400;

struct Pending {
  uint32_t at;
  uint32_t req;
  std::string text;
};

inline std::string line;
inline std::vector<Pending> queue;
inline uint32_t requests = 0, last_req_ms = 0;
// loop state sampling since the last request
inline uint32_t samples = 0, samples_on = 0, enables = 0, total_enables = 0;
inline bool was_on = false, was_warn = false, sampled = false;

inline std::string answer(uint32_t n) {
  char buf[48];
  snprintf(buf, sizeof(buf), "%u,17.%02u,30.59,22.945,5.10\r\n", (unsigned) (10000 + n), (unsigned) (n % 100));
  return buf;
}

inline void push(uint32_t at, uint32_t n, std::string text) { queue.push_back({at, n, std::move(text)}); }

inline void on_request() {
  const uint32_t now = millis();
  const uint32_t n = ++requests;
  const Mode mode = n <= NCASES ? CASES[n - 1] : GOOD;
  ESP_LOGI("sim", "SIM REQ %u mode %s t=%u dt=%u | prev cycle loop on %u/%u samples, enables %u (total %u)",
           (unsigned) n, MODE_NAMES[mode], (unsigned) now, (unsigned) (now - last_req_ms), (unsigned) samples_on,
           (unsigned) samples, (unsigned) enables, (unsigned) total_enables);
  samples = samples_on = enables = 0;
  last_req_ms = now;
  char buf[64];
  switch (mode) {
    case GOOD:
      push(now + ANSWER_MS, n, answer(n));
      break;
    case NONE:
      break;
    case LATE:
      push(now + 1200, n, answer(n));
      break;
    case TEXT:
      snprintf(buf, sizeof(buf), "%u,17.%02u,abc,22.945,5.10\r\n", (unsigned) (10000 + n), (unsigned) (n % 100));
      push(now + ANSWER_MS, n, buf);
      break;
    case FOUR:
      snprintf(buf, sizeof(buf), "%u,17.%02u,30.59,22.945\r\n", (unsigned) (10000 + n), (unsigned) (n % 100));
      push(now + ANSWER_MS, n, buf);
      break;
    case SIX:
      snprintf(buf, sizeof(buf), "%u,17.%02u,30.59,22.945,5.10,1\r\n", (unsigned) (10000 + n), (unsigned) (n % 100));
      push(now + ANSWER_MS, n, buf);
      break;
    case CUT:  // the first 10 characters, no line end
      push(now + ANSWER_MS, n, answer(n).substr(0, 10));
      break;
    case TAIL:  // the end of an answer whose start was lost
      push(now + ANSWER_MS, n, "22.945,5.10\r\n");
      break;
    case NOISE_IDLE:
      push(now + ANSWER_MS, n, answer(n));
      push(now + 2500, n, "99999,99.99,99.99,99.999,9.99\r\n");  // an unsolicited complete line
      push(now + 3000, n, "77,7");                               // a fragment with no line end
      break;
    case LATE_NEXT:  // lands about 200 ms into the next request
      push(now + 5200, n, answer(n));
      break;
  }
}

inline void feed(std::span<const uint8_t> data) {
  for (uint8_t c : data) {
    if (c == '\r') {
      if (line == "GetAllMeasurements!") {
        on_request();
      } else {
        ESP_LOGW("sim", "SIM unexpected command '%s'", line.c_str());
      }
      line.clear();
    } else {
      line.push_back(static_cast<char>(c));
    }
  }
}

template<typename VU> inline void poll(VU *vu, esphome::Component *comp) {
  const uint32_t now = millis();
  for (size_t i = 0; i < queue.size();) {
    if (static_cast<int32_t>(now - queue[i].at) >= 0) {
      std::string shown = queue[i].text;
      while (!shown.empty() && (shown.back() == '\r' || shown.back() == '\n'))
        shown.pop_back();
      ESP_LOGI("sim", "SIM TX for req %u at +%u ms: '%s'", (unsigned) queue[i].req, (unsigned) (now - last_req_ms),
               shown.c_str());
      vu->inject(reinterpret_cast<const uint8_t *>(queue[i].text.data()), queue[i].text.size());
      queue.erase(queue.begin() + i);
    } else {
      i++;
    }
  }
  const bool on = comp->is_in_loop_state();
  const bool warn = comp->status_has_warning();
  samples++;
  if (on)
    samples_on++;
  if (sampled && on && !was_on) {
    enables++;
    total_enables++;
  }
  if (sampled && warn != was_warn)
    ESP_LOGI("sim", "SIM WARN %s at +%u ms", warn ? "on" : "off", (unsigned) (now - last_req_ms));
  was_on = on;
  was_warn = warn;
  sampled = true;
}

}  // namespace smt100sim
