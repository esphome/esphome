#pragma once
// ac_dimmer bench harness v2 (ESP8266). A timer driven generator writes the simulated zero cross on GPIO12
// (jumpered to the dimmer's zero cross input GPIO14): a 500 us high pulse whose falling edge is the crossing, with
// optional alternating jitter, dropped crossings, mid half cycle noise and noise 1 ms before the crossing. The
// generator spins on the cycle counter for the exact edge. Gate GPIO13 is jumpered to GPIO4 and timestamped here
// against the ideal (unjittered) crossing time. Generator timer: CCOMPARE0 (gen_timer 0) when the build under test
// owns timer1 (dev: waveform generator), timer1 (gen_timer 1) when it owns CCOMPARE0 (the PR).
#include <Arduino.h>
#include <cmath>
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/output/float_output.h"
#ifdef ACDM_PEEK
// PR builds: read the dimmer's phase lock state (store_ is protected and AcDimmer is final; an explicit template
// instantiation may name a private member)
#include "esphome/components/ac_dimmer/ac_dimmer.h"
namespace acdm_peek {
using esphome::ac_dimmer::AcDimmer;
using esphome::ac_dimmer::AcDimmerDataStore;
struct StoreTag {
  using type = AcDimmerDataStore AcDimmer::*;
  friend type get(StoreTag);
};
template<typename Tag, typename Tag::type M> struct Rob {
  friend typename Tag::type get(Tag) { return M; }
};
template struct Rob<StoreTag, &AcDimmer::store_>;
}  // namespace acdm_peek
#endif

namespace acdm {
// main.cpp has `using namespace esphome`, so name the wrappers over the global Arduino functions
using esphome::delayMicroseconds;
using esphome::micros;
using esphome::millis;
static constexpr uint8_t ZC_PIN = 12;
static constexpr uint8_t GATE_IN = 4;
static constexpr uint32_t MHZ = 80;
static constexpr uint32_t PULSE_US = 500;
static constexpr uint32_t LEAD_CYC = 8 * MHZ;

#define ACDM_ZC_LEVEL() ((GPI >> ZC_PIN) & 1)
#define ACDM_NOISE_DELAY() delayMicroseconds(2)
static inline uint32_t IRAM_ATTR ccount() {
  uint32_t c;
  __asm__ __volatile__("rsr %0, ccount" : "=a"(c));
  return c;
}

struct Stats {
  uint32_t halves, rises, falls, missed, dbl, high_at_zc, gen_late, gated_drop_halves;
  uint32_t rise_n, rise_off;
  int32_t rise_min, rise_max;
  int64_t rise_sum;
  uint64_t rise_sq;
  uint32_t fall_n, fall_off;
  int32_t fall_min, fall_max;
  int64_t fall_sum;
  uint64_t fall_sq;
  uint32_t w_min, w_max;
  uint32_t fall_past, fall_past_max;       // gate off after the next crossing, and by how much
  uint32_t after_zc, after_max, late_inj;  // gate on after the true crossing (late gate), served-late edges injected
};
static Stats st;

// scenario, written by the main loop
enum : uint8_t { NOISE_NONE = 0, NOISE_MID, NOISE_PRE, NOISE_EARLY };
static uint32_t early_n = 0, lcg = 12345;
// acquisition test: the first three edges after a start come at -2W, -W, 0 (gaps of half cycle + W)
static volatile int32_t acq_w = 0;
static volatile uint8_t acq_left = 0;
static volatile bool acq_pending = false;
static volatile uint8_t early3_left = 0;  // next crossings this many come 550 us early
static volatile bool gate_noise = false;  // a 2 us zero-cross pulse right after each gate-on
static volatile uint32_t gnoise_n = 0;
static uint32_t acq_t0 = 0;
// boot lock time: first generator edge to first gate rise
static volatile uint32_t first_cross = 0, first_rise = 0, crosses = 0, first_rise_cross = 0;
static bool lock_logged = false;
static volatile uint32_t period_cyc = 10000 * MHZ;
static volatile uint32_t period_us = 10000;
static volatile int32_t jitter_us = 0;
static volatile uint8_t noise_mode = NOISE_NONE;
static volatile uint16_t drop_req = 0;
static volatile bool check_halves = false;  // count missed/doubled half cycles
static volatile int32_t exp_rise = -1, exp_fall = -1;
static int gen_timer = 0;
static volatile uint32_t arm_fail = 0;      // ESP32-C3: gptimer re-arms that returned an error
static volatile uint32_t zc_delay_us = 0;   // GPIO interrupts masked this long from each crossing
static volatile uint8_t rand_late_pct = 0;  // this share of crossings masked for a random 800..1500 us
static uint32_t cur_delay = 0;
static volatile uint32_t az_total = 0, miss_total = 0, dbl_total = 0, past_total = 0;
static int min_pm = 100;

// generator state (ISR)
enum : uint8_t { EV_HIGH, EV_LOW, EV_CROSS, EV_UNMASK };
struct Ev {
  uint32_t at;
  uint8_t act;
};
static Ev evs[8];
static uint8_t nev = 0, ei = 0;
static uint32_t t_ideal = 0, kcross = 0, mid_idx = 0;
static int32_t j_cur = 0;
static bool cur_dropped = false, half_dropped = false, was_dropping = false;
static uint16_t drop_left = 0;

// measurement state
static volatile uint32_t ref_us = 0;  // ideal time of the latest crossing (micros)
static volatile uint32_t rises_this_half = 0, pending_next = 0;
static volatile uint32_t last_rise = 0, rise_ref = 0;
// drop/relock tracking
static volatile bool relock_wait = false;
static volatile uint32_t t_restore = 0, relock_us = 0, halves_since_restore = 0, relock_halves = 0;
static volatile uint32_t drop_n = 0;
#ifdef ACDM_DUAL
// dimmer B: rises in the open half cycle and early ones for the next, closed at each crossing like A's
struct StatsB {
  uint32_t rises, falls, with, dbl, past, late, n;
  int32_t mn, mx;
  int64_t sum;
};
static StatsB sb;
static volatile uint32_t b_this_half = 0, b_pending = 0;
#endif

// callers hold interrupts off
static void clear_stats() {
  memset(&st, 0, sizeof(st));
  st.rise_min = st.fall_min = INT32_MAX;
  st.rise_max = st.fall_max = INT32_MIN;
  st.w_min = UINT32_MAX;
}
static void reset_stats() {
  noInterrupts();
  clear_stats();
  interrupts();
}
// snapshot and reset in one critical section, so no event falls between the two windows
static Stats take_stats() {
  noInterrupts();
  Stats s = st;
  clear_stats();
  interrupts();
  return s;
}

static void IRAM_ATTR arm(uint32_t target) {
  if (gen_timer == 0) {
    timer0_write(target);
  } else {
    int32_t d = (int32_t) (target - ccount());
    if (d < 160)
      d = 160;
    timer1_write(d);
  }
}

static void IRAM_ATTR add_ev(int32_t off_cyc, uint8_t act) {
  evs[nev].at = t_ideal + off_cyc;
  evs[nev].act = act;
  nev++;
}

// Build the events of the crossing after the current one
static void IRAM_ATTR prepare_next() {
  t_ideal += period_cyc;
  kcross++;
  nev = ei = 0;
  if (drop_left == 0 && drop_req != 0) {
    drop_left = drop_req;
    drop_n = drop_req;
    drop_req = 0;
  }
  cur_dropped = drop_left > 0;
  if (cur_dropped)
    drop_left--;
  if (jitter_us < 0) {
    // uniform random in +-|jitter_us|
    lcg = lcg * 1664525u + 1013904223u;
    j_cur = (int32_t) ((lcg >> 16) % (uint32_t) (-2 * jitter_us + 1)) + jitter_us;
  } else {
    j_cur = jitter_us == 0 ? 0 : ((kcross & 1) ? jitter_us : -jitter_us);
  }
  if (acq_pending && !cur_dropped && drop_left == 0) {
    acq_pending = false;
    acq_left = 3;
  }
  if (acq_left > 0 && !cur_dropped) {
    acq_left = acq_left - 1;
    j_cur = -(int32_t) acq_left * acq_w;
  }
  if (early3_left > 0 && !cur_dropped) {
    early3_left = early3_left - 1;
    j_cur = -550;
  }
  if (noise_mode == NOISE_EARLY) {
    // the detector pulse ends 470 us early on about 4 % of crossings
    lcg = lcg * 1664525u + 1013904223u;
    if ((lcg >> 24) < 10) {
      j_cur = -470;
      early_n++;
    }
  }
  const int32_t j = j_cur * (int32_t) MHZ;
  if (noise_mode == NOISE_PRE) {
    add_ev(j - 1050 * (int32_t) MHZ, EV_HIGH);
    add_ev(j - 1000 * (int32_t) MHZ, EV_LOW);
  }
  if (!cur_dropped)
    add_ev(j - (int32_t) (PULSE_US * MHZ), EV_HIGH);
  add_ev(j, EV_CROSS);
  cur_delay = zc_delay_us;
  if (rand_late_pct != 0 && !cur_dropped) {
    lcg = lcg * 1664525u + 1013904223u;
    if ((lcg >> 16) % 100 < rand_late_pct) {
      lcg = lcg * 1664525u + 1013904223u;
      cur_delay = 800 + (lcg >> 16) % 701;
    }
  }
#ifdef USE_ESP8266
  if (cur_delay != 0)
    add_ev(j + (int32_t) (cur_delay * MHZ), EV_UNMASK);
#endif
  if (noise_mode == NOISE_MID && (kcross & 1)) {
    static const uint16_t OFFSETS[] = {2000, 4000, 6500, 8000};
    static const uint16_t WIDTHS[] = {5, 50, 300, 1000};
    uint32_t off = OFFSETS[mid_idx % 4], w = WIDTHS[(mid_idx / 4) % 4];
    mid_idx++;
    add_ev(j + (int32_t) ((off - w) * MHZ), EV_HIGH);
    add_ev(j + (int32_t) (off * MHZ), EV_LOW);
  }
}

static void IRAM_ATTR on_cross(uint32_t now) {
  if (!cur_dropped) {
    if (first_cross == 0)
      first_cross = now;
    crosses = crosses + 1;
  }
  // close the half cycle that just ended
  if (check_halves) {
    if (rises_this_half == 0) {
      st.missed++;
      miss_total = miss_total + 1;
    } else if (rises_this_half > 1) {
      st.dbl++;
      dbl_total = dbl_total + 1;
    }
  }
  if (half_dropped && rises_this_half > 0)
    st.gated_drop_halves++;
  if ((GPI >> GATE_IN) & 1)
    st.high_at_zc++;
  st.halves++;
#ifdef ACDM_DUAL
  if (b_this_half > 0)
    sb.with++;
  if (b_this_half > 1)
    sb.dbl++;
  b_this_half = b_pending;
  b_pending = 0;
#endif
  rises_this_half = pending_next;
  pending_next = 0;
  ref_us = now - j_cur;
  half_dropped = cur_dropped;
  if (was_dropping && !cur_dropped) {
    t_restore = now;
    relock_wait = true;
    halves_since_restore = 0;
  }
  halves_since_restore = halves_since_restore + 1;
  was_dropping = cur_dropped;
}

static void IRAM_ATTR gen_isr() {
  for (int guard = 0; guard < 8; guard++) {
    const Ev e = evs[ei];
    if ((int32_t) (e.at - ccount()) > (int32_t) (LEAD_CYC + 100)) {
      arm(e.at - LEAD_CYC);
      if ((int32_t) (e.at - LEAD_CYC - ccount()) > 0)
        return;
      continue;
    }
    while ((int32_t) (e.at - ccount()) > 0) {
    }
    if ((int32_t) (ccount() - e.at) > (int32_t) (3 * MHZ))
      st.gen_late++;
    if (e.act == EV_HIGH) {
      GPOS = 1 << ZC_PIN;
    } else if (e.act == EV_LOW) {
      GPOC = 1 << ZC_PIN;
#ifdef USE_ESP8266
    } else if (e.act == EV_UNMASK) {
      ETS_GPIO_INTR_ENABLE();
#endif
    } else {
#ifdef USE_ESP8266
      if (cur_delay != 0) {
        ETS_GPIO_INTR_DISABLE();
        if (cur_delay != zc_delay_us)
          st.late_inj++;
      }
#endif
      if (!cur_dropped)
        GPOC = 1 << ZC_PIN;
      on_cross(micros());
    }
    if (++ei >= nev)
      prepare_next();
  }
  arm(ccount() + 200 * MHZ);
}

static void IRAM_ATTR gate_isr() {
  uint32_t now = micros();
  bool high = (GPI >> GATE_IN) & 1;
  if (high) {
    if (gate_noise && !ACDM_ZC_LEVEL()) {
      GPOS = 1 << ZC_PIN;
      ACDM_NOISE_DELAY();
      GPOC = 1 << ZC_PIN;
      gnoise_n = gnoise_n + 1;
    }
    st.rises++;
    int32_t since = (int32_t) (now - ref_us);
    if (exp_rise >= (int32_t) period_us / 2 && since < (int32_t) period_us / 2) {
      // a gate due late in the half cycle that went on after the crossing (or was stamped after it)
      st.after_zc++;
      az_total = az_total + 1;
      if (since > 0 && (uint32_t) since > st.after_max)
        st.after_max = since;
      last_rise = now;
      rise_ref = ref_us - period_us;
      return;
    }
    if (exp_rise >= 0 && exp_rise < (int32_t) period_us / 2 && since > (int32_t) period_us - 400) {
      pending_next = pending_next + 1;
      rise_ref = ref_us + period_us;
    } else {
      rises_this_half = rises_this_half + 1;
      rise_ref = ref_us;
    }
    last_rise = now;
    if (first_rise == 0 && first_cross != 0) {
      first_rise = now;
      first_rise_cross = crosses;
    }
    if (relock_wait) {
      relock_wait = false;
      relock_us = now - t_restore;
      relock_halves = halves_since_restore;
    }
    if (exp_rise >= 0) {
      int32_t err = (int32_t) (now - rise_ref) - exp_rise;
      st.rise_n++;
      st.rise_sum += err;
      st.rise_sq += (int64_t) err * err;
      if (err < st.rise_min)
        st.rise_min = err;
      if (err > st.rise_max)
        st.rise_max = err;
      if (err > 100 || err < -100)
        st.rise_off++;
    }
  } else {
    st.falls++;
    uint32_t w = now - last_rise;
    if (w < st.w_min)
      st.w_min = w;
    if (w > st.w_max)
      st.w_max = w;
    int32_t past = (int32_t) (now - rise_ref) - (int32_t) period_us;
    if (past > 0) {
      past_total = past_total + 1;
      st.fall_past++;
      if ((uint32_t) past > st.fall_past_max)
        st.fall_past_max = past;
    }
    if (exp_fall >= 0) {
      int32_t err = (int32_t) (now - rise_ref) - exp_fall;
      st.fall_n++;
      st.fall_sum += err;
      st.fall_sq += (int64_t) err * err;
      if (err < st.fall_min)
        st.fall_min = err;
      if (err > st.fall_max)
        st.fall_max = err;
      if (err > 100 || err < -100)
        st.fall_off++;
    }
  }
}

// method: 0 leading pulse, 1 leading, 2 trailing (min_power 0.1)
static void set_expected(float level, int method) {
  check_halves = level > 0.0f && level < 1.0f;
  if (level >= 1.0f || level <= 0.0f) {
    exp_rise = exp_fall = -1;
    return;
  }
  const uint32_t cyc = period_us;
  float s = std::acos(1 - 2 * level) / 3.14159265f;
  uint32_t value = (uint32_t) roundf(s * 65535);
  uint32_t min_us = cyc * min_pm / 1000;
  if (method == 2) {
    exp_rise = 1;
    exp_fall = std::max((uint32_t) 10, value * (cyc - min_us) / 65535 + min_us);
    return;
  }
  uint32_t en = std::max((uint32_t) 1, ((65535 - value) * (cyc - min_us)) / 65535);
  exp_rise = en;
  exp_fall = method == 0 ? std::max(en + 50, cyc / 10) : cyc;
}

static int program = 0;
static void start(int timer, int prog, int mpm) {
  gen_timer = timer;
  program = prog;
#ifdef ACDM_SEED
  lcg = ACDM_SEED;
#endif
  min_pm = mpm;
  reset_stats();
  pinMode(ZC_PIN, OUTPUT);
  digitalWrite(ZC_PIN, LOW);
  pinMode(GATE_IN, INPUT);
  attachInterrupt(GATE_IN, gate_isr, CHANGE);
  noInterrupts();
  if (program == 4) {
    acq_w = 150;
    acq_left = 3;
    acq_t0 = millis();
  }
  if (program == 7)
    jitter_us = 250;
  t_ideal = ccount() + 5000 * MHZ - period_cyc;
  prepare_next();
  if (gen_timer == 0) {
    timer0_isr_init();
    timer0_attachInterrupt(gen_isr);
  } else {
    timer1_isr_init();
    timer1_attachInterrupt(gen_isr);
    timer1_enable(TIM_DIV1, TIM_EDGE, TIM_SINGLE);
  }
  arm(evs[0].at - LEAD_CYC);
  interrupts();
}

static const char *phase_name = "boot";
static float cur_level = 0;

static esphome::output::FloatOutput *dim_out = nullptr;
static void report_pll(const char *tag) {
#ifdef ACDM_PEEK
  if (dim_out == nullptr)
    return;
  auto *d = static_cast<acdm_peek::AcDimmer *>(dim_out);
  auto &st2 = d->*get(acdm_peek::StoreTag());
  ESP_LOGI("acdm", "PLL %s phase=%s period=%u lock=%u misses=%u early_n=%u", tag, phase_name, (unsigned) st2.period,
           (unsigned) st2.phase, (unsigned) st2.misses, (unsigned) early_n);
#endif
}
static void fast() {
  if ((program != 4 && program != 6 && program != 7 && program != 12) || acq_t0 == 0)
    return;
  uint32_t dt = millis() - acq_t0;
  if ((int32_t) dt < 0)
    return;
  if (dt > (program == 7 ? 5500u : 6000u)) {
    acq_t0 = 0;
    if (lock_logged && t_restore != 0 && (program == 4 || program == 7)) {  // not the boot window
      ESP_LOGI("acdm", "LOCK restart w=%d relock=%s relock_us=%u relock_halves=%u", (int) acq_w,
               relock_wait ? "never" : "yes", (unsigned) relock_us, (unsigned) relock_halves);
    }
    return;
  }
  if (dt >= 1000 && !lock_logged) {
    lock_logged = true;
    if (first_rise != 0) {
      ESP_LOGI("acdm", "LOCK boot first_edge_to_first_gate_us=%u edges=%u", (unsigned) (first_rise - first_cross),
               (unsigned) first_rise_cross);
    } else {
      ESP_LOGI("acdm", "LOCK boot no gate in the first second");
    }
  }
  if (dt > 3000 && (dt / 100) % 5 != 0)
    return;
  Stats s = take_stats();
  int per = -1, lk = -1;
#ifdef ACDM_PEEK
  if (dim_out != nullptr) {
    auto *d = static_cast<acdm_peek::AcDimmer *>(dim_out);
    auto &st2 = d->*get(acdm_peek::StoreTag());
    per = st2.period;
    lk = st2.phase;
  }
#endif
  ESP_LOGI("acdm",
           "ACQ w=%d t=%u period=%d lock=%d halves=%u rises=%u missed=%u rmin=%d rmax=%d past=%u pastmax=%u hi=%u",
           (int) acq_w, (unsigned) dt, per, lk, s.halves, s.rises, s.missed, s.rise_n ? s.rise_min : 0,
           s.rise_n ? s.rise_max : 0, s.fall_past, s.fall_past_max, s.high_at_zc);
}
static void boot(esphome::output::FloatOutput *out, int method) {
  dim_out = out;
  if (program == 7) {
    acq_w = 250;
    acq_t0 = millis();
    cur_level = 0.02f;
    phase_name = "jitboot";
    out->set_level(0.02f);
    set_expected(0.02f, method);
  }
  if (program == 4) {
    cur_level = 0.04f;
    phase_name = "acq";
    out->set_level(0.04f);
    set_expected(0.04f, method);
  }
}
static void log_report(const char *tag, const Stats &s) {
  report_pll(tag);
  auto sd = [](int64_t sum, uint64_t sq, uint32_t n) -> float {
    if (n == 0)
      return 0;
    double m = (double) sum / n;
    double v = (double) sq / n - m * m;
    return v > 0 ? sqrt(v) : 0;
  };
  ESP_LOGI("acdm",
           "WIN %s phase=%s level=%g halves=%u rises=%u falls=%u missed=%u dbl=%u hi_at_zc=%u gen_late=%u "
           "exp_rise=%d exp_fall=%d after_zc=%u after_max=%u late_inj=%u gnoise=%u arm_fail=%u",
           tag, phase_name, (double) (cur_level * 100), s.halves, s.rises, s.falls, s.missed, s.dbl, s.high_at_zc,
           s.gen_late, (int) exp_rise, (int) exp_fall, s.after_zc, s.after_max, s.late_inj, (unsigned) gnoise_n,
           (unsigned) arm_fail);
  if (s.halves == 0)
    ESP_LOGE("acdm", "WIN %s: no crossing in the window, the generator stopped", tag);
  ESP_LOGI("acdm",
           "ERR %s phase=%s level=%g rise n=%u off=%u min=%d max=%d mean=%.1f sd=%.1f | fall n=%u off=%u min=%d "
           "max=%d mean=%.1f sd=%.1f | width min=%u max=%u past=%u pastmax=%u heap=%u",
           tag, phase_name, (double) (cur_level * 100), s.rise_n, s.rise_off, s.rise_n ? s.rise_min : 0,
           s.rise_n ? s.rise_max : 0, s.rise_n ? (double) s.rise_sum / s.rise_n : 0.0,
           sd(s.rise_sum, s.rise_sq, s.rise_n), s.fall_n, s.fall_off, s.fall_n ? s.fall_min : 0,
           s.fall_n ? s.fall_max : 0, s.fall_n ? (double) s.fall_sum / s.fall_n : 0.0,
           sd(s.fall_sum, s.fall_sq, s.fall_n), s.falls ? s.w_min : 0, s.falls ? s.w_max : 0, s.fall_past,
           s.fall_past_max, (unsigned) ESP.getFreeHeap());
}

static void report(const char *tag) { log_report(tag, take_stats()); }

static void set_raw(uint16_t v) {
#ifdef ACDM_PEEK
  auto *d = static_cast<acdm_peek::AcDimmer *>(dim_out);
  (d->*get(acdm_peek::StoreTag())).value = v;
#else
  (void) v;  // not reached: tick() refuses program 11, the only caller, without -DACDM_PEEK
#endif
}

#ifdef ACDM_DUAL
// second dimmer on the same zero-cross input (ESP32-C3 only), gate on GPIO10 with input enabled
static constexpr uint8_t GATE_B = 10;
static volatile uint32_t b_rise_ref = 0;
static volatile int32_t exp_rise_b = -1;
static esphome::output::FloatOutput *dim_b = nullptr;
// callers hold interrupts off
static void clear_b() {
  memset(&sb, 0, sizeof(sb));
  sb.mn = INT32_MAX;
  sb.mx = INT32_MIN;
}
static void reset_b() {
  noInterrupts();
  clear_b();
  interrupts();
}
static void IRAM_ATTR gate_b_isr(void *) {
  uint32_t now = micros();
  if (gpio_ll_get_level(&GPIO, (gpio_num_t) GATE_B)) {
    if (gate_noise && !ACDM_ZC_LEVEL()) {
      gpio_ll_set_level(&GPIO, (gpio_num_t) ZC_PIN, 1);
      ACDM_NOISE_DELAY();
      gpio_ll_set_level(&GPIO, (gpio_num_t) ZC_PIN, 0);
      gnoise_n = gnoise_n + 1;
    }
    sb.rises++;
    uint32_t ref = ref_us;
    if (exp_rise_b >= (int32_t) period_us / 2 && (int32_t) (now - ref) < (int32_t) period_us / 2) {
      // due late in the half cycle that just ended but on after its crossing: that half's, as in gate_isr()
      ref -= period_us;
      sb.late++;
    } else if (exp_rise_b >= 0 && exp_rise_b < (int32_t) period_us / 2 &&
               (int32_t) (now - ref) > (int32_t) period_us - 400) {
      // due just after a crossing the detector has not delivered yet (a late jittered edge), as in gate_isr()
      ref += period_us;
      b_pending = b_pending + 1;
    } else {
      b_this_half = b_this_half + 1;
    }
    b_rise_ref = ref;
    if (exp_rise_b >= 0) {
      int32_t err = (int32_t) (now - ref) - exp_rise_b;
      sb.n++;
      sb.sum += err;
      if (err < sb.mn)
        sb.mn = err;
      if (err > sb.mx)
        sb.mx = err;
    }
  } else {
    sb.falls++;
    if ((int32_t) (now - b_rise_ref) - (int32_t) period_us > 0)
      sb.past++;
  }
}
static void start_b(esphome::output::FloatOutput *b) {
  dim_b = b;
  reset_b();
  ESP_ERROR_CHECK(gpio_set_direction((gpio_num_t) GATE_B, GPIO_MODE_INPUT_OUTPUT));
  ESP_ERROR_CHECK(gpio_set_intr_type((gpio_num_t) GATE_B, GPIO_INTR_ANYEDGE));
  ESP_ERROR_CHECK(gpio_isr_handler_add((gpio_num_t) GATE_B, gate_b_isr, nullptr));
  ESP_ERROR_CHECK(gpio_intr_enable((gpio_num_t) GATE_B));
}
#ifndef ACDM_B_LEVEL
#define ACDM_B_LEVEL 0.04f
#endif
#ifndef ACDM_B_MINPM
#define ACDM_B_MINPM 100
#endif
static void set_expected_b(float level, int method) {
  int32_t r = exp_rise, f = exp_fall;
  bool c = check_halves;
  int mp = min_pm;
  min_pm = ACDM_B_MINPM;
  set_expected(level, method);
  min_pm = mp;
  exp_rise_b = exp_rise;
  exp_rise = r;
  exp_fall = f;
  check_halves = c;
}
// B and A windows end at the same instant and B's with/dbl close at each crossing, so missed = halves - with
static void report_dual() {
  noInterrupts();
  StatsB s = sb;
  Stats a = st;
  clear_b();
  clear_stats();
  interrupts();
  const uint32_t halves = a.halves;
  int per = -1, lk = -1, mi = -1;
#ifdef ACDM_PEEK
  auto *d = static_cast<acdm_peek::AcDimmer *>(dim_b);
  auto &st2 = d->*get(acdm_peek::StoreTag());
  per = st2.period;
  lk = st2.phase;
  mi = st2.misses;
#endif
  ESP_LOGI("acdm",
           "BWIN phase=%s halves=%u rises=%u with=%u missed=%d dbl=%u past=%u late=%u err n=%u min=%d max=%d "
           "mean=%.1f exp=%d period=%d lock=%d misses=%d",
           phase_name, halves, s.rises, s.with, (int) halves - (int) s.with, s.dbl, s.past, s.late, s.n, s.n ? s.mn : 0,
           s.n ? s.mx : 0, s.n ? (double) s.sum / s.n : 0.0, (int) exp_rise_b, per, lk, mi);
  log_report("dual", a);
}
#endif

static void report_drop() {
  noInterrupts();
  Stats s = st;
  bool waiting = relock_wait;
  uint32_t ru = relock_us, rh = relock_halves;
  interrupts();
  ESP_LOGI("acdm",
           "DROP n=%u gated_drop_halves=%u halves=%u rises=%u relock=%s relock_us=%u relock_halves=%u "
           "rise_off=%u rise_min=%d rise_max=%d",
           drop_n, s.gated_drop_halves, s.halves, s.rises, waiting ? "never" : "yes", waiting ? 0 : ru,
           waiting ? 0 : rh, s.rise_off, s.rise_n ? s.rise_min : 0, s.rise_n ? s.rise_max : 0);
}

struct Phase {
  const char *name;
  uint32_t period_cyc, period_us;
  int32_t jitter;
  uint8_t noise;
};
static const Phase SWEEPS[] = {
    {"clean", 10000 * MHZ, 10000, 0, NOISE_NONE},   {"midnoise", 10000 * MHZ, 10000, 0, NOISE_MID},
    {"prenoise", 10000 * MHZ, 10000, 0, NOISE_PRE}, {"jitter", 10000 * MHZ, 10000, 250, NOISE_NONE},
    {"clean60", 666667, 8333, 0, NOISE_NONE},       {"jitter60", 666667, 8333, 250, NOISE_NONE},
    {"early", 10000 * MHZ, 10000, 0, NOISE_EARLY},  {"rand250", 10000 * MHZ, 10000, -250, NOISE_NONE},
};
static const float LEVELS[] = {0.10f, 0.25f, 0.50f, 0.75f, 1.0f};
static const float LOW_LEVELS[] = {0.04f, 0.02f, 0.01f, 0.005f};
static const uint16_t DROPS[] = {1, 1, 1, 1, 1, 2, 3, 7, 8, 8, 9, 12, 30, 100};
static constexpr int NDROP = sizeof(DROPS) / sizeof(DROPS[0]);
static const uint16_t ZCD[] = {500, 1000, 1500, 0};
static constexpr uint32_t LVL_S = 12, ZCD_S = 6;
static uint32_t secs = 0;

// A frequency change comes with a 30 half cycle gap (a real supply never steps without one) unless `step`
static void apply_phase(const Phase &p, bool step = false) {
  if (p.period_cyc != period_cyc && !step)
    drop_req = 30;
  phase_name = p.name;
  period_cyc = p.period_cyc;
  period_us = p.period_us;
  jitter_us = p.jitter;
  noise_mode = p.noise;
}

// Called every second: 15 s boot, sweeps (12 s per level, first 2 s not counted), drops at 50 % (program 0),
// zero-cross interrupt delays, a 50 -> 60 Hz step without a gap (program 0), then hold with a report every 20 s.
// Program 1: low levels with min_power 0, sweeps clean/jitter/prenoise/clean60, delays at 2 %.
static void tick(esphome::output::FloatOutput *out, int method) {
  static const uint8_t SW0[] = {0, 1, 2, 3, 4, 5};
  static const uint8_t SW1[] = {0, 3, 2, 4};
  const uint8_t *sws = program == 0 ? SW0 : SW1;
  const int nsw = program == 0 ? 6 : 4;
  const float *lvls = program == 0 ? LEVELS : LOW_LEVELS;
  const int nlv = program == 0 ? 5 : 4;
  const float base = program == 0 ? 0.5f : 0.02f;
  dim_out = out;
  secs++;
  static char pnm[20];
#ifndef USE_ESP8266
  if (program == 12 || program == 13) {  // served-late edges need the ESP8266's GPIO interrupt mask
    if (secs == 1)
      ESP_LOGE("acdm", "program %d is ESP8266 only", program);
    return;
  }
#endif
#ifndef ACDM_PEEK
  if (program == 11) {  // the raw values need the store access; without it every window would run at 99 %
    if (secs == 1)
      ESP_LOGE("acdm", "program 11 needs a build with -DACDM_PEEK");
    return;
  }
#endif
  if (program == 10) {
    // +-250 us alternating jitter at 60 Hz: 75 % then 50 %, 4 restarts each (30 half cycle gap), 3 windows of 10 s
    // after each, then hold
    static const float LV10[] = {0.75f, 0.50f};
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    if (t == 0) {
      apply_phase(SWEEPS[5]);
      cur_level = 0.75f;
      out->set_level(cur_level);
      set_expected(cur_level, method);
      phase_name = "j60";
      return;
    }
    if (t < 3)
      return;
    uint32_t e = (t - 3) / 33, in = (t - 3) % 33;
    if (e >= 8) {
      if ((t - 3) % 20 == 0) {
        phase_name = "hold";
        report("hold");
      }
      return;
    }
    if (in == 0) {
      float lv = LV10[e / 4];
      if (lv != cur_level) {
        cur_level = lv;
        out->set_level(lv);
      }
      set_expected(lv, method);
      drop_req = 30;
      snprintf(pnm, sizeof(pnm), "j60l%ue%u", (unsigned) (lv * 100 + 0.5f), (unsigned) e % 4);
      phase_name = pnm;
    } else if (in == 2) {
      reset_stats();
    } else if (in == 12 || in == 22 || in == 32) {
      report("j60");
    }
    return;
  }
  if (program == 11) {
    // near full brightness: raw 65534, 65500, 65000, level 99 %, 100 %; 12 s each without then with gate noise
    static const uint16_t RAW[] = {65534, 65500, 65000, 0, 65535};
    if (secs < 15)
      return;
    uint32_t t = secs - 15, k = t / 12, in = t % 12;
    if (k >= 10) {
      if (k == 10 && in == 0) {
        gate_noise = true;
        cur_level = 0.99f;
        out->set_level(0.99f);
        set_raw(65534);
        phase_name = "nfhold65534gn";
        exp_rise = 0;
        exp_fall = -1;
        check_halves = true;
        reset_stats();
      } else if ((t - 120) % 20 == 0) {
        report("nf");
      }
      return;
    }
    uint32_t si = k / 2;
    bool gn = k & 1;
    if (in == 0) {
      gate_noise = gn;
      cur_level = si == 4 ? 1.0f : 0.99f;
      out->set_level(cur_level);
      if (RAW[si] != 0 && RAW[si] != 65535)
        set_raw(RAW[si]);
      exp_rise = si == 4 ? -1 : 0;
      exp_fall = -1;
      check_halves = si != 4;
      snprintf(pnm, sizeof(pnm), "nf%s%s",
               si == 0   ? "65534"
               : si == 1 ? "65500"
               : si == 2 ? "65000"
               : si == 3 ? "99pct"
                         : "100pct",
               gn ? "gn" : "");
      phase_name = pnm;
    } else if (in == 2) {
      reset_stats();
    } else if (in == 11) {
      report("nf");
    }
    return;
  }
  if (program == 12) {
    // zero-cross interrupt served 0.5 / 1 / 1.5 ms late (6 s each) at 2 % then 50 %, then three 550 us early
    // pulses x10 at 50 % (logged by fast()), then hold
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    if (t < 42) {
      uint32_t blk = t / 21, r = t % 21;
      if (r == 0) {
        zc_delay_us = 0;
        cur_level = blk ? 0.5f : 0.02f;
        out->set_level(cur_level);
        phase_name = blk ? "zcd50" : "zcd2";
        return;
      }
      if (r == 2)
        set_expected(cur_level, method);
      if (r < 3)
        return;
      uint32_t d = (r - 3) / 6, in = (r - 3) % 6;
      if (in == 0) {
        zc_delay_us = ZCD[d];
        snprintf(pnm, sizeof(pnm), "zcd%u_l%u", (unsigned) ZCD[d], blk ? 50u : 2u);
        phase_name = pnm;
      } else if (in == 1) {
        reset_stats();
        check_halves = true;
      } else if (in == 5) {
        report("zcd");
      }
      return;
    }
    if (t == 42) {
      zc_delay_us = 0;
      phase_name = "early3";
      return;
    }
    uint32_t u = t - 43;
    if (u < 40 && u % 4 == 0) {
      reset_stats();
      acq_w = -550;
      early3_left = 3;
      acq_t0 = millis();
    } else if (u >= 40 && (u - 40) % 20 == 0) {
      phase_name = "hold";
      report("hold");
    }
    return;
  }
  if (program == 13) {
    // served-late zero-cross edges at random: 20 % of crossings masked for 800..1500 us, 2 %, 300 s
    if (secs == 2) {
      cur_level = 0.02f;
      out->set_level(cur_level);
      set_expected(cur_level, method);
      phase_name = "rlclean";
    }
    {
      // one line per second with any late gate, dark or doubled half cycle, or gate past the crossing
      static uint32_t la = 0, lm = 0, ld = 0, lp = 0;
      uint32_t a = az_total, m = miss_total, d = dbl_total, p = past_total;
      if (secs > 15 && (a != la || m != lm || d != ld || p != lp)) {
        int per = -1, lk = -1;
#ifdef ACDM_PEEK
        auto *dd = static_cast<acdm_peek::AcDimmer *>(dim_out);
        auto &st2 = dd->*get(acdm_peek::StoreTag());
        per = st2.period;
        lk = st2.phase;
#endif
        ESP_LOGI("acdm", "RLEV s=%u phase=%s after_zc=+%u missed=+%u dbl=+%u past=+%u period=%d lock=%d",
                 (unsigned) secs, phase_name, a - la, m - lm, d - ld, p - lp, per, lk);
      }
      la = a;
      lm = m;
      ld = d;
      lp = p;
    }
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    if (t == 0) {
      reset_stats();
    } else if (t == 10) {
      report("rl");
      rand_late_pct = 20;
      phase_name = "randlate";
    } else if (t > 10 && t <= 310 && (t - 10) % 20 == 0) {
      report("rl");
      if (t == 310) {
        rand_late_pct = 0;
        phase_name = "rlafter";
      }
    } else if (t > 310 && (t - 310) % 20 == 0) {
      report("rl");
    }
    return;
  }
#ifdef ACDM_DUAL
  if (program == 14) {
    // two dimmers on one zero-cross input: A 50 % (GPIO7), B 4 % (GPIO10), gate noise from both
    if (secs == 2) {
      cur_level = 0.5f;
      out->set_level(0.5f);
      set_expected(0.5f, method);
      dim_b->set_level(ACDM_B_LEVEL);
      set_expected_b(ACDM_B_LEVEL, method);
      phase_name = "dualnonoise";
    }
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    auto restart = [&]() {
      reset_stats();
      reset_b();
    };
    if (t == 0 || t == 42 || t == 74 || t == 96 || t == 118 || t == 140) {
      restart();
    } else if (t == 10) {
      report_dual();
      gate_noise = true;
      phase_name = "dualgn";
    } else if (t == 20 || t == 30 || t == 52 || t == 62 || t == 84 || t == 106 || t == 128 || t == 150) {
      report_dual();
    } else if (t == 40) {
      report_dual();
      apply_phase(SWEEPS[3]);
      phase_name = "dualgnjit";
    } else if (t == 72) {
      report_dual();
      apply_phase(SWEEPS[0]);
      drop_req = 30;
      phase_name = "dualgnrestart";
    } else if (t == 94) {
      report_dual();
      drop_req = 30;
    } else if (t == 116) {
      report_dual();
      apply_phase(SWEEPS[4]);
      set_expected(0.5f, method);
      set_expected_b(ACDM_B_LEVEL, method);
      phase_name = "dualgn60";
    } else if (t == 138) {
      report_dual();
      apply_phase(SWEEPS[5]);
      phase_name = "dualgnjit60";
    } else if (t == 160) {
      report_dual();
      apply_phase(SWEEPS[0]);
      set_expected(0.5f, method);
      set_expected_b(ACDM_B_LEVEL, method);
      phase_name = "dualhold";
      restart();
    } else if (t > 160 && (t - 160) % 20 == 0) {
      report_dual();
    }
    return;
  }
#endif
  if (program == 7) {
    // +-250 us alternating jitter from boot at 2 %: 8 restarts after a 30 half cycle gap, 6 s apart, then hold
    if (secs < 12)
      return;
    uint32_t t = secs - 12;
    if (t < 48) {
      if (t % 6 == 0) {
        drop_req = 30;
        acq_t0 = millis() + 300;
        reset_stats();
      }
      return;
    }
    if (t < 72) {
      // the same at 60 Hz (the frequency change brings its own 30 half cycle gap)
      if (t == 48) {
        apply_phase(SWEEPS[5]);
        phase_name = "jitboot60";
        set_expected(0.02f, method);
      }
      if (t % 6 == 0) {
        drop_req = 30;
        acq_t0 = millis() + 300;
        reset_stats();
      }
      return;
    }
    if (t == 72) {
      apply_phase(SWEEPS[3]);
      phase_name = "hold";
      set_expected(0.02f, method);
    }
    if ((t - 48) % 20 == 0) {
      phase_name = "hold";
      report("hold");
    }
    return;
  }
  if (program == 8 || program == 9) {
    // gate noise (2 us zero-cross pulse after each gate-on) at 2 %: 20 s clean, zero-cross ISR 0.5/1/1.5 ms late,
    // dropped crossings (30, 30, 100, 100), then hold; all with the gate noise on
    static const uint16_t DR[] = {30, 30, 100, 100};
    if (secs == 2) {
      cur_level = program == 9 ? 0.04f : 0.02f;
      out->set_level(cur_level);
      set_expected(cur_level, method);
      check_halves = true;
      gate_noise = true;
      phase_name = "gn";
    }
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    if (t == 0 || t == 10) {
      reset_stats();
    } else if (t == 10 - 1 || t == 20 - 1) {
      report("gn");
    }
#ifdef USE_ESP8266  // served-late edges need the GPIO interrupt mask
    if (t >= 20 && t < 38) {
      uint32_t d = (t - 20) / 6, in = (t - 20) % 6;
      static const uint16_t Z[] = {500, 1000, 1500};
      static char nm[12];
      if (in == 0) {
        zc_delay_us = Z[d];
        snprintf(nm, sizeof(nm), "gnzcd%u", Z[d]);
        phase_name = nm;
      } else if (in == 1) {
        reset_stats();
      } else if (in == 5) {
        report("gn");
      }
      return;
    }
#endif
    if (t == 38) {
      zc_delay_us = 0;
      phase_name = "gndrop";
      check_halves = false;
    }
    if (t >= 40 && t < 52) {
      uint32_t d = (t - 40) / 3, in = (t - 40) % 3;
      if (in == 0) {
        reset_stats();
        relock_wait = false;
        drop_req = DR[d];
      } else if (in == 2) {
        report_drop();
      }
      return;
    }
    // the first hold window starts after the last drop and its relock
    if (t == 52) {
      phase_name = "gnhold";
      check_halves = true;
      reset_stats();
    } else if (t > 52 && (t - 52) % 20 == 0) {
      report("gn");
    }
    return;
  }
  if (program == 6) {
    // three detector pulses 550 us early, then clean; 10 events 4 s apart at 50 %, logged by fast() for 3 s
    if (secs == 2) {
      cur_level = 0.5f;
      phase_name = "early3";
      out->set_level(0.5f);
      set_expected(0.5f, method);
    }
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    if (t < 40 && t % 4 == 0) {
      reset_stats();
      acq_w = -550;
      early3_left = 3;
      acq_t0 = millis();
    } else if (t >= 40 && (t - 40) % 20 == 0) {
      phase_name = "hold";
      report("hold");
    }
    return;
  }
  if (program == 4) {
    // acquisition: boot start with W=150 (logged by fast()), then from 12 s every 8 s a 30 half cycle gap and a
    // restart with W from the list (twice), then hold with a report every 20 s. Level 4 %.
    static const int16_t WS[] = {0, 150, 300, 600, -150, -300};
    if (secs < 12)
      return;
    uint32_t t = secs - 12;
    uint32_t c = t / 8;
    if (c < 12) {
      if (t % 8 == 0) {
        acq_w = WS[c % 6];
        acq_pending = true;
        drop_req = 30;
        acq_t0 = millis() + 300;
        reset_stats();
      }
      return;
    }
    if (t == 96) {
      phase_name = "hold";
      reset_stats();
      return;
    }
    if ((t - 96) % 20 == 0)
      report("hold");
    return;
  }
  if (program == 3) {
    // long jitter runs at 50 %: 30 s 60 Hz clean, 180 s 60 Hz alternating +-250 us, 120 s 50 Hz random +-250 us,
    // 120 s 50 Hz alternating +-250 us, then 50 Hz clean hold; report every 20 s
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    if (t == 0) {
      apply_phase(SWEEPS[4]);
      cur_level = 0.5f;
      out->set_level(0.5f);
      set_expected(0.5f, method);
      reset_stats();
      return;
    }
    // the frequency changes at 0 and 210 drop 30 half cycles; start those windows after the gap
    if (t == 2 || t == 212)
      reset_stats();
    if (t % 20 == 0 || t == 30 || t == 210 || t == 330 || t == 450)
      report("jl");
    if (t == 30) {
      apply_phase(SWEEPS[5]);
    } else if (t == 210) {
      apply_phase(SWEEPS[7]);
      set_expected(0.5f, method);
    } else if (t == 330) {
      apply_phase(SWEEPS[3]);
    } else if (t == 450) {
      apply_phase(SWEEPS[0]);
      phase_name = "hold";
    }
    return;
  }
  if (program == 2) {
    // early detector pulses: 40 s clean, 240 s early pulses, 60 s jitter, then clean hold; report every 20 s at 50 %
    if (secs < 15)
      return;
    uint32_t t = secs - 15;
    if (t == 0) {
      apply_phase(SWEEPS[0]);
      cur_level = 0.5f;
      out->set_level(0.5f);
      set_expected(0.5f, method);
      reset_stats();
    } else if (t == 40) {
      report("early");
      apply_phase(SWEEPS[6]);
      early_n = 0;
    } else if (t == 280) {
      report("early");
      apply_phase(SWEEPS[3]);
    } else if (t == 340) {
      report("early");
      apply_phase(SWEEPS[0]);
      phase_name = "hold";
    } else if (t % 20 == 0) {
      report("early");
    }
    return;
  }
  if (program > 1) {
    if (secs == 1)
      ESP_LOGE("acdm", "program %d is not in this build", program);
    return;
  }
  if (secs < 15)
    return;
  uint32_t t = secs - 15;
  const uint32_t sweep_len = nlv * LVL_S;
  if (t < nsw * sweep_len) {
    int sw = t / sweep_len;
    uint32_t r = t % sweep_len;
    uint32_t lv = r / LVL_S, in = r % LVL_S;
    if (in == 0) {
      apply_phase(SWEEPS[sws[sw]]);
      cur_level = lvls[lv];
      out->set_level(cur_level);
      check_halves = false;
      exp_rise = exp_fall = -1;
    } else if (in == 2) {
      set_expected(cur_level, method);
      reset_stats();
    } else if (in == LVL_S - 1) {
      report("sweep");
    }
    return;
  }
  t -= nsw * sweep_len;
  const uint32_t drop_len = program == 0 ? NDROP * 3 + 3 : 0;
  if (t < drop_len) {
    if (t == 0) {
      apply_phase(SWEEPS[0]);
      phase_name = "drop";
      cur_level = 0.5f;
      out->set_level(0.5f);
      return;
    }
    if (t == 2) {
      set_expected(0.5f, method);
      check_halves = false;
    }
    uint32_t d = (t - 3) / 3, in = (t - 3) % 3;
    if (t < 3 || d >= (uint32_t) NDROP)
      return;
    if (in == 0) {
      reset_stats();
      relock_wait = false;
      drop_req = DROPS[d];
    } else if (in == 2) {
      report_drop();
      report("drop");
    }
    return;
  }
  t -= drop_len;
#ifdef USE_ESP8266
  // zero-cross interrupt served late: GPIO interrupts masked from the crossing for 0.5 / 1 / 1.5 ms, then none
  const uint32_t zcd_len = 4 * ZCD_S + 3;
#else
  const uint32_t zcd_len = 0;
#endif
  if (t < zcd_len) {
    if (t == 0) {
      apply_phase(SWEEPS[0]);
      phase_name = "zcd0";
      cur_level = base;
      out->set_level(base);
      return;
    }
    if (t == 2)
      set_expected(base, method);
    if (t < 3)
      return;
    uint32_t d = (t - 3) / ZCD_S, in = (t - 3) % ZCD_S;
    static char nm[12];
    if (in == 0) {
      zc_delay_us = ZCD[d];
      snprintf(nm, sizeof(nm), "zcd%u", ZCD[d]);
      phase_name = nm;
    } else if (in == 1) {
      reset_stats();
      check_halves = true;
    } else if (in == ZCD_S - 1) {
      report("zcd");
    }
    return;
  }
  t -= zcd_len;
  const uint32_t step_len = program == 0 ? 2 * LVL_S + 1 : 0;
  if (t < step_len) {
    uint32_t in = t % LVL_S;
    if (t == 0) {
      apply_phase(SWEEPS[4], true);
      phase_name = "step60";
      cur_level = 0.5f;
      out->set_level(0.5f);
      set_expected(0.5f, method);
      reset_stats();
    } else if (in == LVL_S - 1) {
      report("step");
    }
    return;
  }
  t -= step_len;
  if (t == 0) {
    apply_phase(SWEEPS[0]);
    phase_name = "hold";
    cur_level = base;
    out->set_level(base);
    set_expected(base, method);
    reset_stats();
    return;
  }
  if (t % 20 == 0)
    report("hold");
}
}  // namespace acdm
