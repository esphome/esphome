#pragma once
// Scenario runner for the fake ATM90E32 (atmsim.hpp). Three hubs share the bus and the model: hub 0 has no status
// text sensors, hub 1 only frequency_status, hub 2 phase_status a/b/c + frequency_status. All use update_interval
// never; each step loads the scenario's registers, resets the counters, calls one hub's update() and, on the next
// tick (after that hub's loop() read its sensors), logs the register access counts and the malloc count of the cycle.
#include <atomic>
#include "atmsim.hpp"
#include "esphome/components/atm90e32/atm90e32.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

// Counts malloc calls while atmrun::counting is set (link with -Wl,--wrap=malloc)
namespace atmrun {
#ifdef USE_ESP8266
// lx106 has no atomic builtins (__atomic_fetch_add_4); single core, a volatile counter is enough
volatile bool counting{false};
volatile uint32_t mallocs{0};
inline uint32_t malloc_count() { return mallocs; }
#else
std::atomic<bool> counting{false};
std::atomic<uint32_t> mallocs{0};
inline uint32_t malloc_count() { return mallocs.load(); }
inline void count_malloc() { mallocs.fetch_add(1, std::memory_order_relaxed); }
#endif
}  // namespace atmrun
extern "C" void *__real_malloc(size_t size);
#ifdef USE_ESP8266
// In flash this wrapper crash-loops with IllegalInst; it and the counter update stay in IRAM.
extern "C" void *IRAM_ATTR __wrap_malloc(size_t size) {
  if (atmrun::counting)
    atmrun::mallocs = atmrun::mallocs + 1;
  return __real_malloc(size);
}
#else
extern "C" void *__wrap_malloc(size_t size) {
  if (atmrun::counting)
    atmrun::count_malloc();
  return __real_malloc(size);
}
#endif

namespace atmrun {
using namespace esphome;
static const char *const TAG = "run";

enum : uint16_t {
  OI_A = 1 << 15,
  OI_B = 1 << 14,
  OI_C = 1 << 13,
  OV_A = 1 << 12,
  OV_B = 1 << 11,
  OV_C = 1 << 10,
  F_HI = 1 << 15,
  SAG_A = 1 << 14,
  SAG_B = 1 << 13,
  SAG_C = 1 << 12,
  F_LO = 1 << 11,
  LOSS_A = 1 << 10,
  LOSS_B = 1 << 9,
  LOSS_C = 1 << 8,
};

struct Scenario {
  const char *label;
  uint16_t s0, s1, irms_b;
};
static const Scenario SCEN[] = {
    {"clear", 0, 0, 12345},
    {"ovA+fhi", OV_A, F_HI, 12345},
    {"sagB+flo", 0, SAG_B | F_LO, 12345},
    {"oiC+fboth", OI_C, F_HI | F_LO, 12345},
    {"allA+mixB", OI_A | OV_A | OV_B, SAG_A | LOSS_A | LOSS_B, 12345},
    {"lossAll+flo", 0, LOSS_A | LOSS_B | LOSS_C | F_LO, 12345},
    {"noise", 0x03FF, 0x00FF, 12345},
    {"irmsB40A", 0, 0, 40000},
    {"everything", OI_A | OI_B | OI_C | OV_A | OV_B | OV_C,
     SAG_A | SAG_B | SAG_C | LOSS_A | LOSS_B | LOSS_C | F_HI | F_LO, 12345},
    {"clear2", 0, 0, 12345},
};
static constexpr int NSCEN = sizeof(SCEN) / sizeof(SCEN[0]);

inline void load_measurements() {
  auto &R = atmsim::M.R;
  const uint16_t urms[3] = {23012, 23145, 22987};
  const uint16_t irms[3] = {5123, 12345, 789};
  const int32_t p[3] = {3700000, -1000000, 100000};
  const int32_t q[3] = {120000, -45000, 7};
  const int32_t s[3] = {3800000, 1100000, 150000};
  const int32_t ph[3] = {12000, -3000, 1};
  const uint16_t pf[3] = {990, (uint16_t) -850, 500};
  const uint16_t ape[3] = {100, 200, 300};
  const uint16_t ane[3] = {5, 6, 7};
  const uint16_t ang[3] = {125, 3550, 1800};
  const uint16_t ipk[3] = {1000, 0xFF00, 8192};
  for (int i = 0; i < 3; i++) {
    R[0xD9 + i] = urms[i];
    R[0xDD + i] = irms[i];
    R[0xB1 + i] = (uint32_t) p[i] >> 16;
    R[0xC1 + i] = (uint32_t) p[i] & 0xFFFF;
    R[0xB5 + i] = (uint32_t) q[i] >> 16;
    R[0xC5 + i] = (uint32_t) q[i] & 0xFFFF;
    R[0xB9 + i] = (uint32_t) s[i] >> 16;
    R[0xC9 + i] = (uint32_t) s[i] & 0xFFFF;
    R[0xD5 + i] = (uint32_t) ph[i] >> 16;
    R[0xE5 + i] = (uint32_t) ph[i] & 0xFFFF;
    R[0xBD + i] = pf[i];
    R[0x81 + i] = ape[i];
    R[0x85 + i] = ane[i];
    R[0xF9 + i] = ang[i];
    R[0xF5 + i] = ipk[i];
  }
  R[0xF8] = 6001;  // 60.01 Hz
  R[0xFC] = 37;    // chip temperature
}

inline void dump_text_sensors(int s) {
  for (auto *t : App.get_text_sensors()) {
    ESP_LOGI(TAG, "TS S%d %s %s='%s'", s, SCEN[s].label, LOG_STR_ARG(t->get_log_name()), t->state.c_str());
    // Exact bytes of the state (catches garbage or a missing terminator from a flash string copy)
    char hex[3 * 24 + 1] = {0};
    const size_t n = t->state.size() < 24 ? t->state.size() : 24;
    for (size_t i = 0; i < n; i++)
      snprintf(hex + 3 * i, 4, "%02X ", (uint8_t) t->state[i]);
    ESP_LOGI(TAG, "TSHEX S%d %s len=%u %s", s, LOG_STR_ARG(t->get_log_name()), (unsigned) t->state.size(), hex);
  }
}
inline void dump_sensors(int s) {
  for (auto *x : App.get_sensors())
    ESP_LOGI(TAG, "SN S%d %s='%.4f'", s, LOG_STR_ARG(x->get_log_name()), x->state);
}

static int k = -1, pending = -1;
static bool done = false;
inline void tick(atm90e32::ATM90E32Component *const hubs[3]) {
  if (done || (esphome::millis) () < 8000)
    return;
  if (k < 0) {
    atmsim::log_counts("setup");
    load_measurements();
    k = 0;
    return;
  }
  if (pending >= 0) {
    counting = false;
    char label[40];
    const int s = (k - 1) / 3;
    snprintf(label, sizeof(label), "S%d %s hub%d", s, SCEN[s].label, pending);
    atmsim::log_counts(label);
    ESP_LOGI(TAG, "MALLOC S%d hub%d n=%u", s, pending, (unsigned) malloc_count());
    if (pending == 2) {
      dump_text_sensors(s);
      if (s == 0 || s == 7 || s == NSCEN - 1)
        dump_sensors(s);
    }
    pending = -1;
  }
  if (k >= NSCEN * 3) {
    ESP_LOGI(TAG, "ALLDONE");
    done = true;
    return;
  }
  const int s = k / 3, h = k % 3;
  if (h == 0) {
    atmsim::M.R[0x71] = SCEN[s].s0;
    atmsim::M.R[0x72] = SCEN[s].s1;
    atmsim::M.R[0xDE] = SCEN[s].irms_b;
    ESP_LOGI(TAG, "SCEN S%d %s s0=0x%04X s1=0x%04X irmsB=%u", s, SCEN[s].label, SCEN[s].s0, SCEN[s].s1, SCEN[s].irms_b);
  }
  atmsim::reset_counts();
  mallocs = 0;
  counting = true;
  hubs[h]->update();
  pending = h;
  k++;
}
}  // namespace atmrun
