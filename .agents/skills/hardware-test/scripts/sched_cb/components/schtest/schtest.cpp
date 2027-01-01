#include "schtest.hpp"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>

// NOLINTBEGIN: bench-only scheduler test kit with global counters and allocator hooks
#if __has_include("esphome/core/scheduler_callback.h")
#define HAS_SCB
#include "esphome/core/scheduler_callback.h"
#endif
#ifdef USE_ESP8266
#include <Esp.h>
#endif
#ifdef USE_RP2040
#include <Arduino.h>
#include <malloc.h>
#endif
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#define SCHT_TASK_FREERTOS
#endif
#ifdef USE_LIBRETINY
#include <Arduino.h>
#include <FreeRTOS.h>
#include <task.h>
#define SCHT_TASK_FREERTOS
#endif
#ifdef USE_HOST
#include <thread>
#include <chrono>
#define SCHT_TASK_STD
#endif
#ifdef USE_ZEPHYR
#include <zephyr/kernel.h>
#define SCHT_TASK_ZEPHYR
#endif
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SCHT_ASAN
#endif
#endif
#ifdef __SANITIZE_ADDRESS__
#define SCHT_ASAN
#endif
#if (defined(USE_ESP32) || defined(USE_HOST) || defined(USE_ZEPHYR)) && !defined(SCHT_ASAN) && \
    !defined(ESPHOME_THREAD_MULTI_NO_ATOMICS)
#define SCHT_COUNT_NEW
static std::atomic<uint32_t> g_allocs{0};
static std::atomic<int32_t> g_live{0};
void *operator new(size_t n) {
  g_allocs.fetch_add(1, std::memory_order_relaxed);
  g_live.fetch_add(1, std::memory_order_relaxed);
  void *p = malloc(n ? n : 1);
  if (p == nullptr)
    abort();
  return p;
}
void *operator new(size_t n, const std::nothrow_t &) noexcept {
  g_allocs.fetch_add(1, std::memory_order_relaxed);
  void *p = malloc(n ? n : 1);
  if (p != nullptr)
    g_live.fetch_add(1, std::memory_order_relaxed);
  return p;
}
void operator delete(void *p) noexcept {
  if (p != nullptr)
    g_live.fetch_sub(1, std::memory_order_relaxed);
  free(p);
}
void operator delete(void *p, size_t) noexcept {
  if (p != nullptr)
    g_live.fetch_sub(1, std::memory_order_relaxed);
  free(p);
}
#endif

namespace esphome::schtest {

static const char *const TAG = "schtest";
static constexpr const char *LONG = "scheduler-boxed-capture-string-0123456789-abcdefghij";
static SchTest *g_self = nullptr;
static uint32_t g_t0 = 0;
static uint32_t g_ts[16];

static uint32_t free_heap() {
#ifdef USE_ESP8266
  return ESP.getFreeHeap();
#elif defined(USE_ESP32)
  return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
#elif defined(USE_RP2040)
  return rp2040.getFreeHeap();
#elif defined(USE_LIBRETINY)
  return lt_heap_get_free();
#else
  return 0;
#endif
}
#if defined(USE_ESP8266) || defined(USE_ESP32) || defined(USE_RP2040) || defined(USE_LIBRETINY)
static constexpr bool HAVE_FREE_HEAP = true;
#else
static constexpr bool HAVE_FREE_HEAP = false;
#endif
// RP2: getFreeHeap() misses blocks reused inside the arena, so also log mallinfo(); -1 elsewhere
static int32_t arena_used() {
#ifdef USE_RP2040
  return (int32_t) mallinfo().uordblks;
#else
  return -1;
#endif
}
static int32_t arena_size() {
#ifdef USE_RP2040
  return (int32_t) mallinfo().arena;
#else
  return -1;
#endif
}
static int32_t live_allocs() {
#ifdef SCHT_COUNT_NEW
  return g_live.load();
#else
  return -1;
#endif
}
static uint32_t max_block() {
#ifdef USE_ESP8266
  return ESP.getMaxFreeBlockSize();
#elif defined(USE_ESP32)
  return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
#elif defined(USE_LIBRETINY)
  return lt_heap_get_max_alloc();
#else
  return 0;
#endif
}
static uint32_t min_free() {
#ifdef USE_ESP32
  return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
#elif defined(USE_LIBRETINY)
  return lt_heap_get_min_free();
#else
  return 0;
#endif
}
static uint32_t allocs() {
#ifdef SCHT_COUNT_NEW
  return g_allocs.load();
#else
  return 0;
#endif
}
#ifdef SCHT_COUNT_NEW
static constexpr bool HAVE_ALLOCS = true;
#else
static constexpr bool HAVE_ALLOCS = false;
#endif
static bool cap_ok(const SchTest *s, uint32_t t0) { return s == g_self && t0 == g_t0; }
template<typename L> static int fits(const L &) {
#ifdef HAS_SCB
  return SchedulerCallback::FITS_INLINE<L> ? 1 : 0;
#else
  return -1;
#endif
}

#define MEAS(label, idx, lam, expr) \
  do { \
    uint32_t f0_ = free_heap(), a0_ = allocs(); \
    int fit_ = fits(lam); \
    unsigned sz_ = sizeof(lam); \
    g_ts[idx] = millis(); \
    expr; \
    uint32_t f1_ = free_heap(), a1_ = allocs(); \
    /* -1: not measurable on this build */ \
    ESP_LOGI(TAG, "CASE %s size=%u fits_inline=%d call_heap=%d call_allocs=%d", label, sz_, fit_, \
             HAVE_FREE_HEAP ? (int) (f0_ - f1_) : -1, HAVE_ALLOCS ? (int) (a1_ - a0_) : -1); \
  } while (0)

void SchTest::setup() {
  g_self = this;
  this->setup_ms_ = millis();
  this->dr_sp_ = std::make_shared<int>(7);
  ESP_LOGI(TAG, "SCHTEST setup scb=%d cpu_hz=%u soak_s=%u every=%u bench=%d",
#ifdef HAS_SCB
           1,
#else
           0,
#endif
           (unsigned) arch_get_cpu_freq_hz(), (unsigned) this->soak_s_, (unsigned) this->every_, this->bench_);
}

void SchTest::heap_log_(const char *tag) {
  ESP_LOGI(TAG,
           "HEAP %s up=%u free=%u blk=%u min=%u rearm set=%u fired=%u cancel=%u bad=%u dr iter=%u fired=%u bad=%u "
           "spbad=%u task sent=%u ran=%u bad=%u casebad=%u live=%d used=%d arena=%d",
           tag, (unsigned) (millis() / 1000), (unsigned) free_heap(), (unsigned) max_block(), (unsigned) min_free(),
           (unsigned) this->rearm_set_, (unsigned) this->rearm_fired_, (unsigned) this->rearm_cancel_,
           (unsigned) this->rearm_bad_, (unsigned) this->dr_iter_, (unsigned) this->dr_fired_, (unsigned) this->dr_bad_,
           (unsigned) this->dr_sp_bad_, (unsigned) this->t_sent_.load(), (unsigned) this->t_ran_.load(),
           (unsigned) this->t_bad_.load(), (unsigned) this->case_bad_, (int) live_allocs(), (int) arena_used(),
           (int) arena_size());
}

void SchTest::cases_() {
  std::string ls(LONG);
  const uint32_t t0 = millis();
  g_t0 = t0;
  {
    auto l = [this, t0]() {
      bool ok = cap_ok(this, t0);
      if (!ok)
        g_self->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE inline8 elapsed=%u expected=500 lag=%u ok=%d", (unsigned) (millis() - g_ts[0]),
               (unsigned) (g_ts[0] - t0), ok);
    };
    MEAS("inline8_timeout", 0, l, this->set_timeout("c_inl", 500, std::move(l)));
  }
  {
    auto l = [this]() {
      bool ok = this == g_self;
      if (!ok)
        g_self->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE inline4 elapsed=%u expected=550 ok=%d", (unsigned) (millis() - g_ts[1]), ok);
    };
    MEAS("inline4_timeout", 1, l, this->set_timeout("c_inl4", 550, std::move(l)));
  }
  {
    auto l = [this, t0, ls]() {
      bool ok = ls == LONG && cap_ok(this, t0);
      if (!ok)
        this->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE string elapsed=%u expected=700 ok=%d str=%s", (unsigned) (millis() - g_ts[2]), ok,
               ls.c_str());
    };
    MEAS("string_timeout", 2, l, this->set_timeout("c_str", 700, std::move(l)));
  }
  {
    auto sp = std::make_shared<int>(42);
    this->sp_weak_ = sp;
    auto l = [this, t0, sp]() {
      bool ok = *sp == 42 && cap_ok(this, t0);
      if (!ok)
        g_self->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE shared_ptr elapsed=%u expected=300 val=%d use_count=%ld ok=%d",
               (unsigned) (millis() - g_ts[3]), *sp, (long) sp.use_count(), ok);
    };
    MEAS("shared_ptr_timeout", 3, l, this->set_timeout("c_sp", 300, std::move(l)));
    sp.reset();
    ESP_LOGI(TAG, "CASE shared_ptr after_schedule use_count=%ld", (long) this->sp_weak_.use_count());
    this->set_timeout("c_spchk", 600, [this]() {
      bool exp = this->sp_weak_.expired();
      if (!exp)
        this->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE shared_ptr_freed_after_recycle expired=%d", exp);
    });
  }
  {
    std::function<void()> f = [this, t0, ls]() {
      bool ok = ls == LONG && cap_ok(this, t0);
      if (!ok)
        this->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE std_function_rvalue elapsed=%u expected=400 ok=%d", (unsigned) (millis() - g_ts[4]), ok);
    };
    MEAS("std_function_rvalue", 4, f, this->set_timeout("c_fn", 400, std::move(f)));
  }
#ifdef HAS_SCB
  {
    std::function<void()> g = [this, t0]() {
      bool ok = cap_ok(this, t0);
      if (!ok)
        g_self->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE std_function_lvalue elapsed=%u expected=450 ok=%d", (unsigned) (millis() - g_ts[5]), ok);
    };
    MEAS("std_function_lvalue", 5, g, this->set_timeout("c_fnl", 450, g));
    ESP_LOGI(TAG, "CASE std_function_lvalue source_still_callable=%d", (bool) g);
  }
#endif
  {
    auto l = [v = uint64_t{0x1122334455667788ULL}]() {
      bool ok = v == 0x1122334455667788ULL;
      if (!ok)
        g_self->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE u64_align8 elapsed=%u expected=350 ok=%d", (unsigned) (millis() - g_ts[6]), ok);
    };
    MEAS("u64_align8_timeout", 6, l, this->set_timeout("c_u64", 350, std::move(l)));
  }
  {
    auto l = [this, d = 3.25]() {
      bool ok = d == 3.25;
      if (!ok)
        this->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE double elapsed=%u expected=375 ok=%d", (unsigned) (millis() - g_ts[7]), ok);
    };
    MEAS("double_timeout", 7, l, this->set_timeout("c_dbl", 375, std::move(l)));
  }
  {
    auto l = [this, a = uint32_t{0xA1A2A3A4}, b = uint32_t{0xB1B2B3B4}]() {
      uint32_t now = millis();
      bool ok = a == 0xA1A2A3A4 && b == 0xB1B2B3B4;
      if (!ok)
        this->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE interval12 n=%u period=%u expected=1000 ok=%d", (unsigned) this->i12_n_,
               this->i12_n_ ? (unsigned) (now - this->i12_last_) : 0u, ok);
      this->i12_last_ = now;
      if (++this->i12_n_ >= 6)
        this->cancel_interval("c_i12");
    };
    MEAS("interval12", 15, l, this->set_interval("c_i12", 1000, std::move(l)));
  }
  {
    auto l = [this, a = uint32_t{0xC1C2C3C4}, b = uint32_t{0xD1D2D3D4}, c = uint32_t{0xE1E2E3E4}]() {
      uint32_t now = millis();
      bool ok = a == 0xC1C2C3C4 && b == 0xD1D2D3D4 && c == 0xE1E2E3E4;
      if (!ok)
        this->case_bad_++;
      ESP_LOGI(TAG, "CASEFIRE interval16 n=%u period=%u expected=1000 ok=%d", (unsigned) this->i16_n_,
               this->i16_n_ ? (unsigned) (now - this->i16_last_) : 0u, ok);
      this->i16_last_ = now;
      if (++this->i16_n_ >= 6)
        this->cancel_interval("c_i16");
    };
    MEAS("interval16", 15, l, this->set_interval("c_i16", 1000, std::move(l)));
  }
  {
    // mutable inline interval keeps its own state across runs
    auto l = [this, k = uint32_t{0}]() mutable {
      k++;
      ESP_LOGI(TAG, "CASEFIRE mutable_interval k=%u", (unsigned) k);
      if (k >= 3)
        this->cancel_interval("c_mut");
    };
    MEAS("mutable_interval8", 15, l, this->set_interval("c_mut", 700, std::move(l)));
  }
}

static constexpr int BN = 16;
static constexpr int BR = 25;
static uint32_t b_set[BR], b_exec[BR];
static uint32_t med(uint32_t *v, int n) {
  uint32_t t[64];
  std::copy(v, v + n, t);
  std::sort(t, t + n);
  return t[n / 2];
}
static uint32_t mn(uint32_t *v, int n) { return *std::min_element(v, v + n); }

template<typename Mk> static void bench_one(Component *c, Mk mk, int r, uint32_t delay = 1) {
  uint32_t c0 = arch_get_cpu_cycle_count();
  for (int i = 0; i < BN; i++)
    App.scheduler.set_timeout(c, static_cast<const char *>(nullptr), delay, mk());
  uint32_t c1 = arch_get_cpu_cycle_count();
  delayMicroseconds(2500);
  uint32_t c2 = arch_get_cpu_cycle_count();
  App.scheduler.call(millis());
  uint32_t c3 = arch_get_cpu_cycle_count();
  App.scheduler.call(millis());
  uint32_t c4 = arch_get_cpu_cycle_count();
  b_set[r] = (c1 - c0) / BN;
  uint32_t full = c3 - c2, empty = c4 - c3;
  b_exec[r] = full > empty ? (full - empty) / BN : 0;
}

static const char *const VARS[] = {"inline8_this", "inline12_this_a_b", "boxed16_this_a_b_c", "boxed_string",
                                   "defer_inline8"};
static uint32_t loop_base[10], loop_20[10];

void SchTest::bench_round_() {
  const int nvar = 5;
  int v = this->bench_round_n_ / BR, r = this->bench_round_n_ % BR;
  if (v < nvar) {
    std::string s(LONG);
    switch (v) {
      case 0:
        bench_one(this, [this]() { return [this]() { this->bench_cnt_++; }; }, r);
        break;
      case 1:
        bench_one(
            this, [this]() { return [this, a = uint32_t{1}, b = uint32_t{2}]() { this->bench_cnt_ += a + b; }; }, r);
        break;
      case 2:
        bench_one(
            this,
            [this]() {
              // pointer-sized captures, so it is boxed on 64-bit host (24-byte slot) as on 32-bit (12-byte slot)
              return [this, a = uintptr_t{1}, b = uintptr_t{2}, c = uintptr_t{3}]() { this->bench_cnt_ += a + b + c; };
            },
            r);
        break;
      case 3:
        bench_one(this, [this, &s]() { return [this, s]() { this->bench_cnt_ += s.size(); }; }, r);
        break;
      case 4:
        bench_one(this, [this]() { return [this]() { this->bench_cnt_++; }; }, r, 0);
        break;
      default:
        break;
    }
    if (r == BR - 1) {
      ESP_LOGI(TAG, "BENCH var=%s set_med=%u set_min=%u exec_med=%u exec_min=%u n=%d rounds=%d", VARS[v],
               (unsigned) med(b_set, BR), (unsigned) mn(b_set, BR), (unsigned) med(b_exec, BR),
               (unsigned) mn(b_exec, BR), BN, BR);
    }
    this->bench_round_n_++;
    return;
  }
  int k = this->bench_round_n_ - nvar * BR;
  auto measure = []() {
    uint32_t c0 = arch_get_cpu_cycle_count();
    for (int i = 0; i < 200; i++)
      App.scheduler.call(millis());
    return (arch_get_cpu_cycle_count() - c0) / 200;
  };
  if (k < 10) {
    loop_base[k] = measure();
  } else if (k == 10) {
    for (uint32_t i = 0; i < 20; i++)
      this->set_interval(3000 + i, 1000, [this]() { this->bench_cnt_++; });
  } else if (k < 13) {
    // let them move from to_add_ into the heap
  } else if (k < 23) {
    loop_20[k - 13] = measure();
  } else {
    for (uint32_t i = 0; i < 20; i++)
      this->cancel_interval(3000 + i);
    ESP_LOGI(TAG, "BENCH loop call_base_med=%u call_base_min=%u call_with20_med=%u call_with20_min=%u",
             (unsigned) med(loop_base, 10), (unsigned) mn(loop_base, 10), (unsigned) med(loop_20, 10),
             (unsigned) mn(loop_20, 10));
    this->phase_ = 4;
    return;
  }
  this->bench_round_n_++;
}

static const char *const BK_NAMES[8] = {"bk0", "bk1", "bk2", "bk3", "bk4", "bk5", "bk6", "bk7"};
static const char *const RS_NAMES[8] = {"rs0", "rs1", "rs2", "rs3", "rs4", "rs5", "rs6", "rs7"};
static uint32_t g_rs_dtor = 0, g_rs_fired = 0;
// Destructor schedules a named timeout: the re-entry pattern
struct Resched {
  Component *comp;
  int i;
  ~Resched() {
    g_rs_dtor++;
    Component *c = this->comp;
    App.scheduler.set_timeout(c, RS_NAMES[this->i], 300, [c]() { g_rs_fired++; });
  }
};

static uint32_t g_own_fired = 0, g_own_bad = 0;
struct OwnResched {
  Component *comp;
  ~OwnResched() {
    Component *c = this->comp;
    ESP_LOGI(TAG, "GUARD dontrun destructor reschedules its own key");
    App.scheduler.set_timeout(c, "own", 300, []() { g_own_fired++; });
  }
};
static const char RX_NAMES[7] = {'a', 'b', 'c', 'd', 'e', 'x', 'o'};
static const uint32_t RX_EXP[7] = {4, 8, 8, 8, 8, 0, 0};
static uint32_t g_victim = 0, g_victimi = 0, g_canc_dtor = 0, g_victimi_at_dtor = 0;
// original callbacks of cases d and e that ran, so a dropped callback that only freed its capture fails
static uint32_t g_rx_ran = 0, g_rx_ran0 = 0;
struct Canceller {
  Component *comp;
  ~Canceller() {
    g_canc_dtor++;
    g_victimi_at_dtor = g_victimi;
    App.scheduler.cancel_timeout(this->comp, "victim");
    App.scheduler.cancel_interval(this->comp, "victimi");
  }
};

void SchTest::rx_start_(int c) {
  this->rx_d0_ = g_rs_dtor;
  this->rx_f0_ = g_rs_fired;
  this->rx_v0_ = g_victim;
  this->rx_c0_ = g_canc_dtor;
  this->rx_o0_ = g_own_fired;
  this->rx_ob0_ = g_own_bad;
  this->rx_cb0_ = this->case_bad_;
  g_rx_ran0 = g_rx_ran;
  ESP_LOGD(TAG, "RX start case=%c cycle=%u", RX_NAMES[c], (unsigned) this->rx_cycle_);
  auto mk = [this](int i) {
    auto sp = std::make_shared<Resched>();
    sp->comp = this;
    sp->i = i;
    return sp;
  };
  switch (c) {
    case 0:  // a: cancelled in the heap, popped when it reaches the top (fewer than 5 removed)
      for (int i = 0; i < 4; i++)
        this->set_timeout(BK_NAMES[i], 400, [this, sp = mk(i)]() { this->case_bad_++; });
      this->set_timeout("rxc", 100, [this]() {
        for (int i = 0; i < 4; i++)
          this->cancel_timeout(BK_NAMES[i]);
      });
      break;
    case 1:  // b: cancelled while still in to_add_
      for (int i = 0; i < 8; i++)
        this->set_timeout(BK_NAMES[i], 10000, [this, sp = mk(i)]() { this->case_bad_++; });
      for (int i = 0; i < 8; i++)
        this->cancel_timeout(BK_NAMES[i]);
      break;
    case 2:  // c: 8 cancelled in the heap, full cleanup
      for (int i = 0; i < 8; i++)
        this->set_timeout(BK_NAMES[i], 10000, [this, sp = mk(i)]() { this->case_bad_++; });
      this->set_timeout("rxc", 100, [this]() {
        for (int i = 0; i < 8; i++)
          this->cancel_timeout(BK_NAMES[i]);
      });
      break;
    case 3:  // d: freed after the timeout runs
      for (int i = 0; i < 8; i++)
        this->set_timeout(BK_NAMES[i], 100 + i, [sp = mk(i)]() { g_rx_ran++; });
      break;
    case 4:  // e: named defer (defer queue on ESP32)
      for (int i = 0; i < 8; i++)
        App.scheduler.set_timeout(this, BK_NAMES[i], 0, [sp = mk(i)]() { g_rx_ran++; });
      break;
    case 5: {  // x: destructor cancels another pending timeout and an interval
      this->set_timeout("victim", 600, []() { g_victim++; });
      this->set_interval("victimi", 300, []() { g_victimi++; });
      auto sp = std::make_shared<Canceller>();
      sp->comp = this;
      this->set_timeout("cx", 100, [this, sp = std::move(sp)]() {});
      break;
    }
    case 6: {  // o: SCHEDULER_DONT_RUN capture whose destructor reschedules its own key
      // shorter than the 1200 ms verdict, so an original that survives the replace is counted
      this->set_timeout("own", 600, []() { g_own_bad++; });
      auto sp = std::make_shared<OwnResched>();
      sp->comp = this;
      this->set_timeout("own", SCHEDULER_DONT_RUN, [this, sp = std::move(sp)]() { g_own_bad++; });
      break;
    }
  }
}

void SchTest::rx_check_(int c) {
  uint32_t d = g_rs_dtor - this->rx_d0_, f = g_rs_fired - this->rx_f0_;
  bool ok;
  uint32_t kept;
  if (c <= 4) {
    // a cancelled timeout that still ran also frees its capture, so d and f alone would match
    ok = d == RX_EXP[c] && f == RX_EXP[c] && this->case_bad_ == this->rx_cb0_ &&
         (c < 3 || g_rx_ran - g_rx_ran0 == RX_EXP[c]);
    kept = f;
    this->rx_exp_[c] += RX_EXP[c];
  } else if (c == 5) {
    uint32_t v = g_victim - this->rx_v0_, vi = g_victimi - g_victimi_at_dtor, cd = g_canc_dtor - this->rx_c0_;
    ok = v == 0 && vi == 0 && cd == 1;
    kept = ok;
    this->rx_exp_[c] += 1;
    if (!ok || this->rx_single_) {
      ESP_LOGI(TAG, "RX case=x victim_fired=%u victim_interval_runs_after_dtor=%u canceller_dtor=%u", (unsigned) v,
               (unsigned) vi, (unsigned) cd);
    }
  } else {
    uint32_t of = g_own_fired - this->rx_o0_, ob = g_own_bad - this->rx_ob0_;
    ok = of == 1 && ob == 0;
    kept = ok;
    this->rx_exp_[c] += 1;
    if (!ok || this->rx_single_) {
      ESP_LOGI(TAG, "RX case=o own_fired=%u bad=%u", (unsigned) of, (unsigned) ob);
    }
  }
  this->rx_kept_[c] += kept;
  if (!ok)
    this->rx_fail_[c]++;
  if (!ok || this->rx_single_) {
    ESP_LOGI(TAG, "RX case=%c cycle=%u dtor=%u fired=%u ran=%u cancelled_ran=%u ok=%d free=%u blk=%u", RX_NAMES[c],
             (unsigned) this->rx_cycle_, (unsigned) d, (unsigned) f, (unsigned) (g_rx_ran - g_rx_ran0),
             (unsigned) (this->case_bad_ - this->rx_cb0_), ok, (unsigned) free_heap(), (unsigned) max_block());
  }
}

void SchTest::rx_single(char c) {
  const char *const p = static_cast<const char *>(memchr(RX_NAMES, c, sizeof(RX_NAMES)));
  // an rx: N run owns the rx state; loop() checks the verdict so it does not depend on the scheduler under test
  if (p == nullptr || this->rx_busy_ || this->rx_n_ != 0) {
    ESP_LOGW(TAG, "RX case=%c rejected (unknown, busy or rx: N configured)", c);
    return;
  }
  this->rx_single_ = true;
  this->rx_busy_ = true;
  this->rx_case_ = p - RX_NAMES;
  this->rx_t_ = millis();
  this->rx_start_(this->rx_case_);
}

void SchTest::rx_step_(uint32_t now) {
  if (!this->rx_busy_) {
    this->rx_busy_ = true;
    this->rx_t_ = now;
    this->rx_start_(this->rx_case_);
    return;
  }
  if (now - this->rx_t_ < 1200)
    return;
  this->rx_check_(this->rx_case_);
  this->rx_busy_ = false;
  if (++this->rx_case_ < 7)
    return;
  this->rx_case_ = 0;
  this->rx_cycle_++;
  if (this->rx_cycle_ % 5 == 0 || this->rx_cycle_ >= this->rx_n_) {
    char buf[160];
    size_t pos = 0;
    for (int i = 0; i < 7; i++) {
      pos = buf_append_printf(buf, sizeof(buf), pos, " %c=%u/%u fail=%u", RX_NAMES[i], (unsigned) this->rx_kept_[i],
                              (unsigned) this->rx_exp_[i], (unsigned) this->rx_fail_[i]);
    }
    ESP_LOGI(TAG, "RXSUM cycles=%u%s free=%u blk=%u min=%u used=%d arena=%d", (unsigned) this->rx_cycle_, buf,
             (unsigned) free_heap(), (unsigned) max_block(), (unsigned) min_free(), (int) arena_used(),
             (int) arena_size());
  }
  if (this->rx_cycle_ >= this->rx_n_) {
    ESP_LOGI(TAG, "RXDONE");
    this->phase_ = 7;
    this->phase_t_ = now;
  }
}

#ifdef SCHT_TASK_FREERTOS
#ifdef USE_ESP32
static constexpr uint32_t TASK_STACK = 4096;  // bytes on ESP-IDF
#else
static constexpr uint32_t TASK_STACK = 1024;  // words on LibreTiny FreeRTOS
#endif
static void task_fn(void *arg) {
  static_cast<SchTest *>(arg)->task_body();
  vTaskDelete(nullptr);
}
static void task_sleep() {
#ifdef ESPHOME_DEBUG_SCHEDULER
  vTaskDelay(pdMS_TO_TICKS(50));
#else
  vTaskDelay(1);
#endif
}
#elif defined(SCHT_TASK_STD)
static void task_sleep() {
#ifdef ESPHOME_DEBUG_SCHEDULER
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
#else
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
}
#elif defined(SCHT_TASK_ZEPHYR)
K_THREAD_STACK_DEFINE(g_sch_stack, 2048);
static struct k_thread g_sch_thread;
static void task_fn_z(void *a, void *, void *) { static_cast<SchTest *>(a)->task_body(); }
static void task_sleep() {
#ifdef ESPHOME_DEBUG_SCHEDULER
  k_msleep(50);
#else
  k_msleep(1);
#endif
}
#endif
#if defined(SCHT_TASK_FREERTOS) || defined(SCHT_TASK_STD) || defined(SCHT_TASK_ZEPHYR)
#define SCHT_HAS_TASK
void SchTest::task_body() {
  uint32_t seq = 0;
  while (this->t_run_.load()) {
    for (int i = 0; i < 2; i++) {
      seq++;
      std::string s(LONG);
      App.scheduler.set_timeout(this, static_cast<const char *>(nullptr), 0, [this, s, seq]() {
        if (s != LONG || seq == 0)
          ++this->t_bad_;
        ++this->t_ran_;
      });
      ++this->t_sent_;
    }
    task_sleep();
  }
}
#endif

void SchTest::soak_step_() {
  static const std::string rearm_str(LONG);
  // by soak step, not loop count, so every: N still mixes sets and cancels
  const uint32_t n = this->dr_iter_ / 2;
  if (n % 100 >= 95) {
    // gap so the timer fires now and then
  } else if (n % 37 == 0) {
    this->cancel_timeout("rearm");
    this->rearm_cancel_++;
  } else {
    this->set_timeout("rearm", 50, [this, s = rearm_str]() {
      if (s != LONG)
        this->rearm_bad_++;
      this->rearm_fired_++;
    });
    this->rearm_set_++;
  }
  std::string s(LONG);
  for (int i = 0; i < 2; i++) {
    this->set_timeout("dr", 1000, [this, s]() { this->dr_fired_++; });
    this->set_timeout("dr", SCHEDULER_DONT_RUN, [this, s, sp = this->dr_sp_]() { this->dr_bad_++; });
    if (this->dr_sp_.use_count() != 1)
      this->dr_sp_bad_++;
    this->dr_iter_++;
  }
}

// idle_mode 1: the destructor runs when the timer that held the capture has run and is recycled;
// idle_mode 2: when the timer is cancelled from loop(). Either way it schedules a 2 s timer and logs its lateness.
struct IdleResched {
  explicit IdleResched(SchTest *c) : comp(c) {}
  ~IdleResched() { this->comp->idle_resched(); }
  SchTest *comp;
};

void SchTest::idle_resched() {
  const uint32_t t = millis();
  if (this->idle_mode_ == 2) {
    ESP_LOGI(TAG, "IDLE destructor ran %u ms after the cancel", (unsigned) (t - this->idle_t_));
  }
  this->idle_t_ = t;
  this->set_timeout("idle2s", 2000, [this]() {
    ESP_LOGI(TAG, "IDLE mode=%u n=%u late_ms=%d", (unsigned) this->idle_mode_, (unsigned) this->idle_n_,
             (int) (millis() - this->idle_t_) - 2000);
    if (++this->idle_n_ < 10) {
      this->idle_trigger_();
    } else {
      ESP_LOGI(TAG, "IDLEDONE");
    }
  });
}

void SchTest::idle_trigger_() {
  if (this->idle_mode_ == 2) {
    this->set_timeout("idletrig", 700, [this]() {
      // longer than the loop interval, so loop() cancels it before it can run
      this->set_timeout("idlecv", this->idle_loop_ms_ + 10000,
                        [this, sp = std::make_shared<IdleResched>(this)]() { this->case_bad_++; });
      this->idle_cancel_pending_ = true;  // cancelled from loop(), outside the scheduler pass
    });
    return;
  }
  this->set_timeout("idletrig", 700, [sp = std::make_shared<IdleResched>(this)]() {});
}

void SchTest::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  this->loops_++;
  if (this->rx_single_ && this->rx_busy_ && now - this->rx_t_ >= 1200) {
    this->rx_check_(this->rx_case_);
    this->rx_busy_ = false;
  }
  if (this->idle_cancel_pending_) {
    this->idle_cancel_pending_ = false;
    this->idle_t_ = millis();
    this->cancel_timeout("idlecv");
  }
  // host millis() counts from the machine's boot, so time from setup()
  const uint32_t up = now - this->setup_ms_;
  switch (this->phase_) {
    case 0:
      if (this->idle_loop_ms_ != 0) {
        if (up >= 8000) {
          ESP_LOGI(TAG, "IDLE start loop_interval=%u mode=%u", (unsigned) this->idle_loop_ms_,
                   (unsigned) this->idle_mode_);
          App.set_loop_interval(this->idle_loop_ms_);
          this->idle_trigger_();
          this->phase_ = 99;  // no phase runs after this
        }
        break;
      }
      if (up + 3000 >= this->start_ms_) {
        for (int i = 0; i < 12; i++)
          App.scheduler.set_timeout(this, static_cast<const char *>(nullptr), 1, [this]() { this->bench_cnt_++; });
        this->phase_ = 1;
      }
      break;
    case 1:
      if (up >= this->start_ms_) {
        this->heap_log_("cases_start");
        this->cases_();
        this->phase_t_ = now;
        this->phase_ = 2;
      }
      break;
    case 2:
      if (now - this->phase_t_ >= 8000) {
        this->heap_log_("cases_end");
        this->phase_ = this->rx_n_ ? 20 : (this->bench_ ? 3 : 4);
        if (this->rx_n_) {
          ESP_LOGI(TAG, "RXSTART cycles=%u", (unsigned) this->rx_n_);
        }
      }
      break;
    case 20:
      this->rx_step_(now);
      break;
    case 3:
      this->bench_round_();
      break;
    case 4:
      this->soak_start_ = now;
      this->last_heap_log_ = now;
      this->h0_free_ = free_heap();
      this->h0_blk_ = max_block();
      this->heap_log_("soak_start");
#ifdef SCHT_HAS_TASK
      this->t_run_ = true;
#if defined(SCHT_TASK_FREERTOS)
      if (xTaskCreate(task_fn, "schtask", TASK_STACK, this, 1, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "TASKFAIL worker task not created, the soak has no cross-task defers");
      }
#elif defined(SCHT_TASK_STD)
      std::thread([this]() { this->task_body(); }).detach();
#elif defined(SCHT_TASK_ZEPHYR)
      k_thread_create(&g_sch_thread, g_sch_stack, K_THREAD_STACK_SIZEOF(g_sch_stack), task_fn_z, this, nullptr, nullptr,
                      K_PRIO_PREEMPT(8), 0, K_NO_WAIT);
#endif
#endif
      this->phase_ = 5;
      break;
    case 5:
      if (this->loops_ % this->every_ == 0)
        this->soak_step_();
      if (now - this->last_heap_log_ >= 30000) {
        this->last_heap_log_ = now;
        this->heap_log_("soak");
      }
      if (now - this->soak_start_ >= this->soak_s_ * 1000) {
        this->cancel_timeout("rearm");
        this->t_run_ = false;
        this->phase_t_ = now;
        this->phase_ = 6;
      }
      break;
    case 6:
      if (now - this->phase_t_ >= 3000) {
        this->heap_log_("soak_end");
        ESP_LOGI(TAG, "ALLDONE start_free=%u start_blk=%u end_free=%u end_blk=%u", (unsigned) this->h0_free_,
                 (unsigned) this->h0_blk_, (unsigned) free_heap(), (unsigned) max_block());
        this->phase_t_ = now;
        this->phase_ = 7;
      }
      break;
    case 7:
      if (now - this->phase_t_ >= 60000) {
        this->phase_t_ = now;
        this->heap_log_("idle");
      }
      break;
  }
}

}  // namespace esphome::schtest
// NOLINTEND
