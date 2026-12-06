#include "hbm.hpp"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef USE_ESP8266
#include <Esp.h>
#endif
#ifdef USE_LIBRETINY
#include <lt_api.h>
#endif
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif

// Read the scheduler's private pool members without changing the scheduler: explicit instantiation skips access
// checks. Rename these if the scheduler's pool members are renamed.
namespace esphome::hbm {
struct PoolSizeTag {};
struct PoolHeadTag {};
struct LockTag {};
template<auto M, typename Tag> struct Rob {
  friend constexpr auto rob(Tag) { return M; }
};
constexpr auto rob(PoolHeadTag);
template struct Rob<&Scheduler::scheduler_item_pool_head_, PoolHeadTag>;
constexpr auto rob(LockTag);
template struct Rob<&Scheduler::lock_, LockTag>;
#ifdef ESPHOME_DEBUG_SCHEDULER
// The pool size counter exists only with debug_scheduler; without it pool=walk and pend stays 0
constexpr auto rob(PoolSizeTag);
template struct Rob<&Scheduler::scheduler_item_pool_size_, PoolSizeTag>;
#endif

static const char *const TAG = "hbm";

uint32_t HeapBurstMonitor::free_() const {
#ifdef USE_ESP8266
  return EspClass::getFreeHeap();
#elif defined(USE_LIBRETINY)
  return lt_heap_get_free();
#elif defined(USE_ESP32)
  return heap_caps_get_free_size(MALLOC_CAP_8BIT);
#else
  return 0;
#endif
}
uint32_t HeapBurstMonitor::blk_() const {
#ifdef USE_ESP8266
  return EspClass::getMaxFreeBlockSize();
#elif defined(USE_LIBRETINY)
  return lt_heap_get_max_alloc();
#elif defined(USE_ESP32)
  return heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
#else
  return 0;
#endif
}
// Under the scheduler lock: another task (LibreTiny's async_tcp) may pop a pool item mid-walk
void HeapBurstMonitor::pool_(uint32_t &size, uint32_t &walk) const {
  LockGuard guard(App.scheduler.*rob(LockTag{}));
  walk = 0;
  for (auto *it = App.scheduler.*rob(PoolHeadTag{}); it != nullptr && walk < 100000; it = it->next_free)
    walk++;
#ifdef ESPHOME_DEBUG_SCHEDULER
  size = App.scheduler.*rob(PoolSizeTag{});
#else
  size = walk;
#endif
}

void HeapBurstMonitor::setup() {
  ESP_LOGI(TAG, "HBMBOOT free=%u blk=%u", (unsigned) this->free_(), (unsigned) this->blk_());
}

void HeapBurstMonitor::sample() {
  uint32_t f = this->free_();
  if (f < this->min_free_)
    this->min_free_ = f;
  if (f < this->win_min_free_)
    this->win_min_free_ = f;
  uint32_t ps, walk;
  this->pool_(ps, walk);
  if (ps > this->pool_max_)
    this->pool_max_ = ps;
#ifdef USE_ESP8266
  // getMaxFreeBlockSize walks the heap; only take it near the low-water mark
  if (f > this->win_min_free_ + 512)
    return;
#endif
  uint32_t b = this->blk_();
  if (b < this->min_blk_)
    this->min_blk_ = b;
  if (b < this->win_min_blk_)
    this->win_min_blk_ = b;
  // In #23428 the pool size also counts items waiting for release_pending_(); the walk counts only the pool list
  uint32_t pend = ps - walk;
  if (pend > this->pend_max_)
    this->pend_max_ = pend;
  if (pend > this->win_pend_max_)
    this->win_pend_max_ = pend;
}

void HeapBurstMonitor::on_msg(uint8_t path) {
  this->msgs_[path]++;
  this->sample();
}

void HeapBurstMonitor::reset_window() {
  this->win_min_free_ = UINT32_MAX;
  this->win_min_blk_ = UINT32_MAX;
  this->win_pend_max_ = 0;
}

void HeapBurstMonitor::report(const char *tag) {
  uint32_t ps, walk;
  this->pool_(ps, walk);
  ESP_LOGI(TAG,
           "HBM %s free=%u blk=%u wmin=%u wminblk=%u min=%u minblk=%u pool=%u walk=%u poolmax=%u wpend=%u pendmax=%u "
           "m=%u,%u,%u,%u chain=%u/%u wave=%u/%u",
           tag, (unsigned) this->free_(), (unsigned) this->blk_(), (unsigned) this->win_min_free_,
           (unsigned) this->win_min_blk_, (unsigned) this->min_free_, (unsigned) this->min_blk_, (unsigned) ps,
           (unsigned) walk, (unsigned) this->pool_max_, (unsigned) this->win_pend_max_, (unsigned) this->pend_max_,
           (unsigned) this->msgs_[0], (unsigned) this->msgs_[1], (unsigned) this->msgs_[2], (unsigned) this->msgs_[3],
           (unsigned) this->chain_started_, (unsigned) this->chain_done_, (unsigned) this->wave_done_,
           (unsigned) (this->wave_n_ * this->wave_gens_));
}

static std::string make_str(uint32_t s, uint32_t tag) {
  std::string r(s < 8 ? 8 : s, 'x');
  char b[9];
  snprintf(b, sizeof(b), "%08u", (unsigned) tag);
  memcpy(&r[0], b, 8);
  return r;
}

void HeapBurstMonitor::wave_step_(const std::string &s, uint32_t gen) {
  this->sample();
  this->wave_done_++;
  if (gen + 1 < this->wave_gens_) {
    // Successor (and its string copy) allocated while the earlier callables of this pass may still wait to be freed
    this->set_timeout(100, [this, copy = s, gen]() { this->wave_step_(copy, gen + 1); });
    this->sample();
  }
}

// Allocates a copy and a boxed timeout while the earlier callables of this pass may still wait to be freed
void HeapBurstMonitor::alloc_follow_up_(const std::string &s) {
  this->set_timeout(50, [this, copy = s]() { this->sample(); });
  this->sample();
}

void HeapBurstMonitor::cmd(const std::string &c) {
  ESP_LOGI(TAG, "HBMCMD %s", c.c_str());
  // "op [a [b [d]]]": the op word, then up to three unsigned numbers
  char op[16] = {0};
  const char *p = c.c_str();
  size_t n = strcspn(p, " ");
  memcpy(op, p, n < sizeof(op) - 1 ? n : sizeof(op) - 1);
  p += n;
  uint32_t v[3] = {0, 0, 0};
  for (auto &x : v) {
    char *end;
    x = static_cast<uint32_t>(strtoul(p, &end, 10));
    p = end;
  }
  uint32_t a = v[0], b = v[1], d = v[2];
  if (strcmp(op, "rep") == 0) {
    this->report("REP");
  } else if (strcmp(op, "win") == 0) {
    this->report("WIN");
    this->reset_window();
  } else if (strcmp(op, "chain") == 0) {
    // chain PAR_PER_S QUE_PER_S SECONDS
    this->chain_par_rate_ = a;
    this->chain_que_rate_ = b;
    this->chain_until_ = millis() + d * 1000;
    this->chain_last_ = millis();
    this->chain_par_acc_ = this->chain_que_acc_ = 0;
  } else if (strcmp(op, "wave") == 0) {
    // wave N GENS SIZE: N boxed timeouts due at the same time, each re-arming itself GENS times
    this->wave_n_ = a;
    this->wave_gens_ = b;
    this->wave_done_ = 0;
    for (uint32_t i = 0; i < a; i++) {
      std::string s = make_str(d, i);
      this->set_timeout(100, [this, s = std::move(s)]() { this->wave_step_(s, 0); });
    }
  } else if (strcmp(op, "cancel") == 0) {
    // cancel N SIZE: N named boxed timeouts, cancelled together on the next loop
    for (uint32_t i = 0; i < a; i++) {
      std::string s = make_str(b, i);
      this->set_timeout(1000 + i, 10000, [s = std::move(s)]() { ESP_LOGW(TAG, "cancelled one ran %s", s.c_str()); });
    }
    this->cancel_pending_ = a;
  } else if (strcmp(op, "defer") == 0) {
    // defer N SIZE: N defers with a boxed capture, all run in one scheduler pass, each allocating a follow-up
    for (uint32_t i = 0; i < a; i++) {
      std::string s = make_str(b, i);
      this->defer([this, s = std::move(s)]() { this->alloc_follow_up_(s); });
    }
  } else if (strcmp(op, "cxs") == 0) {
    // cxs N SIZE: N named boxed 10 s timeouts; a 100 ms timeout cancels them all and schedules N boxed 1 ms
    // timeouts, so the next pass frees the N cancelled ones at its end while the N new ones run and each allocate
    for (uint32_t i = 0; i < a; i++) {
      std::string s = make_str(b, i);
      this->set_timeout(3000 + i, 10000, [s = std::move(s)]() { ESP_LOGW(TAG, "cancelled cxs ran %s", s.c_str()); });
    }
    this->cxs_n_ = a;
    this->cxs_s_ = b;
    this->set_timeout(100, [this]() {
      for (uint32_t i = 0; i < this->cxs_n_; i++) {
        this->cancel_timeout(3000 + i);
        std::string s = make_str(this->cxs_s_, i);
        this->set_timeout(1, [this, s = std::move(s)]() { this->alloc_follow_up_(s); });
      }
    });
  } else if (strcmp(op, "rearm") == 0) {
    // rearm N SIZE: set N named boxed timeouts, then set each again before it fires (cancel + add), as a
    // debounce does
    for (uint32_t pass = 0; pass < 2; pass++) {
      for (uint32_t i = 0; i < a; i++) {
        std::string s = make_str(b, i);
        this->set_timeout(2000 + i, 300, [this, s = std::move(s)]() { this->sample(); });
        this->sample();  // the replaced generation may be freed before the next loop sample
      }
    }
  }
}

void HeapBurstMonitor::loop() {
  this->sample();
  const uint32_t now = App.get_loop_component_start_time();
  if (this->cancel_pending_ != 0) {
    for (uint32_t i = 0; i < this->cancel_pending_; i++)
      this->cancel_timeout(1000 + i);
    this->cancel_pending_ = 0;
  }
  if (this->chain_until_ != 0) {
    if ((int32_t) (now - this->chain_until_) >= 0) {
      this->chain_until_ = 0;
    } else {
      uint32_t dt = now - this->chain_last_;
      this->chain_last_ = now;
      this->chain_par_acc_ += this->chain_par_rate_ * dt;
      this->chain_que_acc_ += this->chain_que_rate_ * dt;
      while (this->chain_par_acc_ >= 1000) {
        this->chain_par_acc_ -= 1000;
        this->chain_started_++;
        this->exec_par_(make_str(40, this->chain_started_));
      }
      while (this->chain_que_acc_ >= 1000) {
        this->chain_que_acc_ -= 1000;
        this->chain_started_++;
        this->exec_que_(make_str(40, this->chain_started_));
      }
    }
  }
  if (now - this->last_report_ >= 5000) {
    this->last_report_ = now;
    this->report("T");
  }
}

}  // namespace esphome::hbm
