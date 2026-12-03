#include "concurrent_cancel_component.h"
#include "esphome/core/hal.h"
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

// Producer threads schedule a batch of short kept timeouts and long cancel targets, wait until the
// main loop has moved the batch into the heap, then cancel the targets from the background. The
// cancellations race with the main loop running kept callbacks, its cleanup of removed items and
// its to_add_ processing. The threads are not joined here: the main loop stays live until loop()
// sees them finish.
void SchedulerConcurrentCancelComponent::run_concurrent_cancel_test() {
  ESP_LOGI(TAG, "Starting concurrent cancel test");
  for (auto &e : this->executions_)
    e.store(0);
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
        // Two loop() passes mean a whole scheduler call ran in between, and each call moves to_add_
        // into the heap first, so the cancels below find the batch there
        const uint32_t seen = this->loop_count_.load();
        const auto limit = std::chrono::steady_clock::now() + HANDSHAKE_LIMIT;
        while (this->loop_count_.load() - seen < 2) {
          if (std::chrono::steady_clock::now() > limit) {
            this->handshake_timeouts_.fetch_add(1);
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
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
  const uint32_t now = millis();
  if (this->state_ == 1 && this->threads_done_.load() == NUM_THREADS) {
    for (auto &th : this->threads_)
      th.join();
    this->threads_.clear();
    ESP_LOGI(TAG, "All producer threads finished");
    // Up to MAX_LOGICALLY_DELETED_ITEMS - 1 cancelled targets can be left in the heap, reclaimed only
    // once they reach the top, which another due item (the app's freelist trim) can block. Cancelling
    // DRAIN more items from the heap pushes the removed count over the threshold, so the next
    // scheduler call runs a full cleanup whatever else is in the heap.
    for (uint32_t id = TOTAL; id < TOTAL + DRAIN; id++)
      this->set_timeout(id, CANCEL_TARGET_MS, [this]() { this->drain_ran_.fetch_add(1); });
    this->drain_loop_count_ = loop_count;
    this->state_ = 2;
    return;
  }
  // Two loop() passes: a whole scheduler call has moved the drain items into the heap
  if (this->state_ == 2 && loop_count - this->drain_loop_count_ >= 2) {
    for (uint32_t id = TOTAL; id < TOTAL + DRAIN; id++) {
      if (!this->cancel_timeout(id))
        this->cancel_failed_.fetch_add(1);
    }
    this->check_deadline_ = now + RECLAIM_WAIT_MS;
    this->state_ = 3;
  }
  if (this->state_ != 3)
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
           "handshake_timeouts=%d drain_ran=%d blocker_ran=%d",
           kept_ok, kept_missing, duplicate, cancelled_ran, this->cancel_failed_.load(), this->reclaimed_.load(),
           this->handshake_timeouts_.load(), this->drain_ran_.load(), this->blocker_ran_.load());
  ESP_LOGI(TAG, "Concurrent cancel test finished");
}

}  // namespace esphome::scheduler_concurrent_cancel_component
