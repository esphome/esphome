#include "concurrent_cancel_component.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include <chrono>

namespace esphome::scheduler_concurrent_cancel_component {

static const char *const TAG = "scheduler_concurrent_cancel";

// Kept timeouts fire while other threads are still cancelling; cancel targets would only fire
// long after the test has checked that they were all reclaimed.
static constexpr uint32_t KEPT_MS = 30;
static constexpr uint32_t CANCEL_TARGET_MS = 8000;
static constexpr uint32_t RECLAIM_WAIT_MS = 3000;
// Due before any cancel target but after the reclaim check, which ends well within this
static constexpr uint32_t BLOCKER_MS = CANCEL_TARGET_MS - 1000;
static constexpr auto HANDSHAKE_LIMIT = std::chrono::seconds(2);
// Decrement check: its targets sit behind a live blocker, so only a full cleanup can reclaim them
static constexpr uint32_t DEC_SELF_MS = 10;
static constexpr uint32_t DEC_BLOCKER_MS = CANCEL_TARGET_MS - 1000;
static constexpr uint32_t DEC_STEP_LIMIT_MS = 2000;
// Bounds the wait for missing callbacks once the producers have finished
static constexpr uint32_t DEFER_WAIT_MS = 6000;

// Counts its own destruction once (moved-from copies don't count): a cancelled timeout's boxed
// callback is destroyed only when the scheduler reclaims the item.
struct ReclaimSentinel {
  explicit ReclaimSentinel(std::atomic<int> *counter) : counter(counter) {}
  ReclaimSentinel(ReclaimSentinel &&other) noexcept : counter(other.counter) { other.counter = nullptr; }
  ReclaimSentinel(const ReclaimSentinel &) = delete;
  ReclaimSentinel &operator=(const ReclaimSentinel &) = delete;
  ReclaimSentinel &operator=(ReclaimSentinel &&) = delete;
  ~ReclaimSentinel() {
    if (this->counter != nullptr)
      this->counter->fetch_add(1);
  }
  std::atomic<int> *counter;
};

void SchedulerConcurrentCancelComponent::setup() { ESP_LOGCONFIG(TAG, "SchedulerConcurrentCancelComponent setup"); }

// Bounded wait from either side of a handshake between a producer thread and a callback
template<typename T> void SchedulerConcurrentCancelComponent::wait_for_(const std::atomic<T> &value, int target) {
  const auto limit = std::chrono::steady_clock::now() + HANDSHAKE_LIMIT;
  while (value.load() < target) {
    if (std::chrono::steady_clock::now() > limit) {
      this->handshake_timeouts_.fetch_add(1);
      return;
    }
    std::this_thread::yield();
  }
}

void SchedulerConcurrentCancelComponent::join_threads_() {
  for (auto &th : this->threads_)
    th.join();
  this->threads_.clear();
}

// Producer threads schedule a batch of short kept timeouts, long cancel targets and one timeout that
// cancels itself while running, wait until that one has started, then cancel the targets from the
// background. The cancellations race with the main loop running callbacks, recycling the
// self-cancelled item, its cleanup of removed items and its to_add_ processing. The threads are not
// joined here: the main loop stays live until loop() sees them finish.
void SchedulerConcurrentCancelComponent::run_concurrent_cancel_test() {
  ESP_LOGI(TAG, "Starting concurrent cancel test");
  for (auto &e : this->executions_)
    e.store(0);
  for (auto &e : this->self_started_)
    e.store(0);
  this->self_cancelled_.store(0);
  this->pre_drain_reclaimed_ = 0;
  this->threads_done_.store(0);
  this->reclaimed_.store(0);
  this->cancel_failed_.store(0);
  this->handshake_timeouts_.store(0);
  this->drain_ran_.store(0);
  this->blocker_ran_.store(0);
  // Stays at the heap top while the targets are cancelled, so the scheduler can't pop them off the
  // top as they come due: only full_cleanup_removed_items_() (which clears to_remove_) reclaims them
  this->set_timeout(BLOCKER_ID, BLOCKER_MS, [this]() { this->blocker_ran_.fetch_add(1); });
  this->state_ = 1;
  this->threads_.reserve(NUM_THREADS);
  for (int t = 0; t < NUM_THREADS; t++) {
    this->threads_.emplace_back([this, t]() {
      const uint32_t base = t * TIMEOUTS_PER_THREAD;
      for (uint32_t start = 0; start < TIMEOUTS_PER_THREAD; start += BATCH) {
        for (uint32_t id = base + start; id < base + start + BATCH; id++) {
          if (id % 2 == 0) {
            this->set_timeout(id, CANCEL_TARGET_MS, [this, id, s = ReclaimSentinel(&this->reclaimed_)]() {
              this->executions_[id].fetch_add(1);
            });
          } else {
            this->set_timeout(id, KEPT_MS, [this, id]() { this->executions_[id].fetch_add(1); });
          }
        }
        const int self_index = t * BATCHES_PER_THREAD + start / BATCH;
        const uint32_t self_id = SELF_CANCEL_BASE + self_index;
        this->set_timeout(self_id, KEPT_MS, [this, self_id, self_index]() {
          this->self_started_[self_index].store(1);
          // The item stays in the heap until this callback returns, so this marks it removed and the
          // main loop then recycles it and decrements the removed count
          if (this->cancel_timeout(self_id))
            this->self_cancelled_.fetch_add(1);
        });
        // The batch's timeouts were added together, so once the self-cancelling one runs the whole
        // batch is in the heap; cancelling right away interleaves with its recycling on the main loop
        this->wait_for_(this->self_started_[self_index], 1);
        for (uint32_t id = base + start; id < base + start + BATCH; id += 2) {
          if (!this->cancel_timeout(id))
            this->cancel_failed_.fetch_add(1);
        }
      }
      this->threads_done_.fetch_add(1);
    });
  }
}

void SchedulerConcurrentCancelComponent::loop() {
  const uint32_t loop_count = this->loop_count_.fetch_add(1) + 1;
  const uint32_t now = App.get_loop_component_start_time();
  if (this->defer_running_) {
    this->defer_step_(now);
    return;
  }
  if (this->dec_state_ != 0) {
    this->decrement_step_(loop_count, now);
    return;
  }
  if (this->state_ == 1 && this->threads_done_.load() == NUM_THREADS) {
    this->join_threads_();
    ESP_LOGI(TAG, "All producer threads finished");
    this->drain_loop_count_ = loop_count;
    this->state_ = 2;
    return;
  }
  // Two loop() passes: a whole scheduler call ran after the last cancel. With an exact removed count,
  // it has done a full cleanup unless fewer than MAX_LOGICALLY_DELETED_ITEMS targets remain; a lost
  // producer increment leaves more behind, which the drain below would otherwise hide.
  if (this->state_ == 2 && loop_count - this->drain_loop_count_ >= 2) {
    this->pre_drain_reclaimed_ = this->reclaimed_.load();
    // Cancelling DRAIN more items from the heap pushes the removed count over the threshold, so the
    // remaining targets are reclaimed by a full cleanup even though the blocker holds the heap top
    for (uint32_t id = TOTAL; id < TOTAL + DRAIN; id++)
      this->set_timeout(id, CANCEL_TARGET_MS, [this]() { this->drain_ran_.fetch_add(1); });
    this->drain_loop_count_ = loop_count;
    this->state_ = 3;
    return;
  }
  // Two loop() passes: a whole scheduler call has moved the drain items into the heap
  if (this->state_ == 3 && loop_count - this->drain_loop_count_ >= 2) {
    for (uint32_t id = TOTAL; id < TOTAL + DRAIN; id++) {
      if (!this->cancel_timeout(id))
        this->cancel_failed_.fetch_add(1);
    }
    this->check_deadline_ = now + RECLAIM_WAIT_MS;
    this->state_ = 4;
  }
  if (this->state_ != 4)
    return;
  int kept_done = 0;
  for (int id = 1; id < TOTAL; id += 2)
    kept_done += this->executions_[id].load() != 0;
  if ((this->reclaimed_.load() == TOTAL_CANCELLED && kept_done == TOTAL - TOTAL_CANCELLED) ||
      static_cast<int32_t>(now - this->check_deadline_) >= 0)
    this->report_results_();
}

void SchedulerConcurrentCancelComponent::report_results_() {
  this->state_ = 0;
  this->cancel_timeout(BLOCKER_ID);
  int kept_ok = 0, kept_missing = 0, duplicate = 0, cancelled_ran = 0;
  for (int id = 0; id < TOTAL; id++) {
    const uint8_t runs = this->executions_[id].load();
    if (runs > 1)
      duplicate++;
    if (id % 2 == 0) {
      if (runs != 0)
        cancelled_ran++;
    } else if (runs == 1) {
      kept_ok++;
    } else if (runs == 0) {
      kept_missing++;
    }
  }
  ESP_LOGI(TAG,
           "Results: kept_ok=%d kept_missing=%d duplicate=%d cancelled_ran=%d cancel_failed=%d reclaimed=%d "
           "handshake_timeouts=%d drain_ran=%d blocker_ran=%d self_cancelled=%d pre_drain_reclaimed=%d",
           kept_ok, kept_missing, duplicate, cancelled_ran, this->cancel_failed_.load(), this->reclaimed_.load(),
           this->handshake_timeouts_.load(), this->drain_ran_.load(), this->blocker_ran_.load(),
           this->self_cancelled_.load(), this->pre_drain_reclaimed_);
  ESP_LOGI(TAG, "Concurrent cancel test finished");
}

void SchedulerConcurrentCancelComponent::schedule_dec_targets_(uint32_t base, std::atomic<int> *reclaimed) {
  for (uint32_t id = base; id < base + DEC_TARGETS; id++)
    this->set_timeout(id, CANCEL_TARGET_MS, [s = ReclaimSentinel(reclaimed)]() {});
}

void SchedulerConcurrentCancelComponent::cancel_dec_targets_(uint32_t first, uint32_t last) {
  for (uint32_t id = first; id < last; id++) {
    if (!this->cancel_timeout(id))
      this->dec_cancel_failed_++;
  }
}

// Main-loop only check that the decrement for a self-cancelled running item is not lost: with the
// removed count exact, four cancelled targets stay below the full-cleanup threshold and are not
// reclaimed until a fifth is cancelled. A missed decrement would push the count over it one early.
void SchedulerConcurrentCancelComponent::run_decrement_test() {
  ESP_LOGI(TAG, "Starting decrement test");
  this->dec_reset_reclaimed_.store(0);
  this->dec_reclaimed_.store(0);
  this->dec_self_cancelled_ = 0;
  this->dec_early_reclaimed_ = -1;
  this->dec_cancel_failed_ = 0;
  this->set_timeout(DEC_BLOCKER_ID, DEC_BLOCKER_MS, []() {});
  // Cancelling these forces a full cleanup, which leaves the removed count at exactly zero
  this->schedule_dec_targets_(DEC_RESET_BASE, &this->dec_reset_reclaimed_);
  this->dec_loop_count_ = this->loop_count_.load();
  this->dec_state_ = 1;
}

void SchedulerConcurrentCancelComponent::decrement_step_(uint32_t loop_count, uint32_t now) {
  // Two loop() passes: a whole scheduler call ran since the last step
  const bool settled = loop_count - this->dec_loop_count_ >= 2;
  const bool expired = this->dec_state_ >= 2 && static_cast<int32_t>(now - this->dec_deadline_) >= 0;
  if (this->dec_state_ == 1 && settled) {
    this->cancel_dec_targets_(DEC_RESET_BASE, DEC_RESET_BASE + DEC_TARGETS);
    this->dec_deadline_ = now + DEC_STEP_LIMIT_MS;
    this->dec_state_ = 2;
  } else if (this->dec_state_ == 2 && (this->dec_reset_reclaimed_.load() == DEC_TARGETS || expired)) {
    this->set_timeout(DEC_SELF_ID, DEC_SELF_MS, [this]() {
      // Still in the heap while running: marked removed now, recycled with a decrement after returning
      if (this->cancel_timeout(DEC_SELF_ID))
        this->dec_self_cancelled_++;
    });
    this->schedule_dec_targets_(DEC_TARGET_BASE, &this->dec_reclaimed_);
    this->dec_loop_count_ = loop_count;
    this->dec_deadline_ = now + DEC_STEP_LIMIT_MS;
    this->dec_state_ = 3;
  } else if (this->dec_state_ == 3 && ((this->dec_self_cancelled_ != 0 && settled) || expired)) {
    // The scheduler call that ran the self-cancelling timeout has already recycled it
    this->cancel_dec_targets_(DEC_TARGET_BASE, DEC_TARGET_BASE + DEC_TARGETS - 1);
    this->dec_loop_count_ = loop_count;
    this->dec_state_ = 4;
  } else if (this->dec_state_ == 4 && loop_count - this->dec_loop_count_ >= 3) {
    // At least two scheduler calls ran with four removed items behind the blocker
    this->dec_early_reclaimed_ = this->dec_reclaimed_.load();
    this->cancel_dec_targets_(DEC_TARGET_BASE + DEC_TARGETS - 1, DEC_TARGET_BASE + DEC_TARGETS);
    this->dec_deadline_ = now + DEC_STEP_LIMIT_MS;
    this->dec_state_ = 5;
  } else if (this->dec_state_ == 5 && (this->dec_reclaimed_.load() == DEC_TARGETS || expired)) {
    this->dec_state_ = 0;
    this->cancel_timeout(DEC_BLOCKER_ID);
    ESP_LOGI(TAG,
             "Decrement results: self_cancelled=%d early_reclaimed=%d reclaimed=%d reset_reclaimed=%d cancel_failed=%d",
             this->dec_self_cancelled_, this->dec_early_reclaimed_, this->dec_reclaimed_.load(),
             this->dec_reset_reclaimed_.load(), this->dec_cancel_failed_);
    ESP_LOGI(TAG, "Decrement test finished");
  }
}

// Background threads defer() while the main loop drains the defer queue: every deferred callback
// must run exactly once, including each thread's last one, which is added during a drain with
// nothing after it.
void SchedulerConcurrentCancelComponent::run_defer_test() {
  ESP_LOGI(TAG, "Starting defer test");
  for (auto &e : this->defer_runs_)
    e.store(0);
  for (auto &e : this->defer_pushed_)
    e.store(0);
  this->defer_threads_done_.store(0);
  this->handshake_timeouts_.store(0);
  this->defer_deadline_ = App.get_loop_component_start_time() + DEFER_WAIT_MS;
  this->defer_running_ = true;
  this->threads_.reserve(DEFER_THREADS);
  for (int t = 0; t < DEFER_THREADS; t++)
    this->threads_.emplace_back([this, t]() { this->defer_producer_(t); });
}

// Defers item idx as a callback that holds the drain running it until thread t has deferred
// `until` items, then waits for it to run.
void SchedulerConcurrentCancelComponent::hold_drain_(int t, int idx, int until) {
  this->defer([this, t, idx, until]() {
    this->defer_runs_[idx].fetch_add(1);
    this->wait_for_(this->defer_pushed_[t], until);
  });
  this->defer_pushed_[t].fetch_add(1);
  this->wait_for_(this->defer_runs_[idx], 1);
}

void SchedulerConcurrentCancelComponent::defer_producer_(int t) {
  const int base = t * DEFERS_PER_THREAD;
  const int last = base + DEFERS_PER_THREAD - 1;
  const auto push = [this, t](int idx) {
    this->defer([this, idx]() { this->defer_runs_[idx].fetch_add(1); });
    this->defer_pushed_[t].fetch_add(1);
  };
  for (int idx = base; idx < last - 1; idx++) {
    push(idx);
    // Spread over several loop passes so the drains overlap the producers
    if (idx % 10 == 0)
      std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  this->hold_drain_(t, last - 1, DEFERS_PER_THREAD);
  push(last);
  this->defer_threads_done_.fetch_add(1);
}

void SchedulerConcurrentCancelComponent::defer_step_(uint32_t now) {
  if (this->defer_threads_done_.load() != DEFER_THREADS)
    return;
  int executed = 0, missing = 0;
  for (const auto &e : this->defer_runs_) {
    const uint8_t runs = e.load();
    executed += runs;
    missing += runs == 0;
  }
  if (missing != 0 && static_cast<int32_t>(now - this->defer_deadline_) < 0)
    return;
  this->join_threads_();
  this->defer_running_ = false;
  ESP_LOGI(TAG, "Defer results: executed=%d missing=%d handshake_timeouts=%d", executed, missing,
           this->handshake_timeouts_.load());
  ESP_LOGI(TAG, "Defer test finished");
}

}  // namespace esphome::scheduler_concurrent_cancel_component
