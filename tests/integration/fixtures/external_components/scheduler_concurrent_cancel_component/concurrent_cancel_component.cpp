#include "concurrent_cancel_component.h"
#include "esphome/core/log.h"
#include <chrono>

namespace esphome::scheduler_concurrent_cancel_component {

static const char *const TAG = "scheduler_concurrent_cancel";

static constexpr uint32_t TIMEOUT_MS = 500;
// Long enough for the main loop to move a batch from to_add_ into the heap before it is cancelled
static constexpr auto SETTLE = std::chrono::milliseconds(40);
static constexpr uint32_t CHECK_ID = 1000000;

void SchedulerConcurrentCancelComponent::setup() { ESP_LOGCONFIG(TAG, "SchedulerConcurrentCancelComponent setup"); }

// Producer threads schedule timeouts, then cancel every other one from the background while the
// main loop keeps running call(), so cancellations race with its cleanup of removed items and its
// to_add_ processing. All cancels finish before the first timeout fires.
// The threads are not joined here: the main loop stays live until loop() sees them finish.
void SchedulerConcurrentCancelComponent::run_concurrent_cancel_test() {
  ESP_LOGI(TAG, "Starting concurrent cancel test");
  for (auto &e : this->executions_)
    e.store(0);
  this->threads_done_.store(0);
  this->running_ = true;
  this->threads_.reserve(NUM_THREADS);
  for (int t = 0; t < NUM_THREADS; t++) {
    this->threads_.emplace_back([this, t]() {
      const uint32_t base = t * TIMEOUTS_PER_THREAD;
      for (uint32_t i = 0; i < TIMEOUTS_PER_THREAD; i++) {
        const uint32_t id = base + i;
        this->set_timeout(id, TIMEOUT_MS, [this, id]() { this->executions_[id].fetch_add(1); });
        if (i % 20 == 19) {
          std::this_thread::sleep_for(SETTLE);
          for (uint32_t j = i - 19; j <= i; j += 2)
            this->cancel_timeout(base + j);
        }
      }
      this->threads_done_.fetch_add(1);
    });
  }
}

void SchedulerConcurrentCancelComponent::loop() {
  if (!this->running_ || this->threads_done_.load() != NUM_THREADS)
    return;
  this->running_ = false;
  for (auto &th : this->threads_)
    th.join();
  this->threads_.clear();
  ESP_LOGI(TAG, "All producer threads finished");
  this->set_timeout(CHECK_ID, TIMEOUT_MS * 3, [this]() { this->check_results_(); });
}

void SchedulerConcurrentCancelComponent::check_results_() {
  int kept_ok = 0, kept_missing = 0, duplicate = 0, cancelled_ran = 0;
  for (int id = 0; id < TOTAL; id++) {
    const uint8_t runs = this->executions_[id].load();
    const bool cancelled = (id % TIMEOUTS_PER_THREAD) % 2 == 0;
    if (runs > 1)
      duplicate++;
    if (cancelled) {
      if (runs != 0)
        cancelled_ran++;
    } else if (runs == 1) {
      kept_ok++;
    } else if (runs == 0) {
      kept_missing++;
    }
  }
  ESP_LOGI(TAG, "Results: kept_ok=%d kept_missing=%d duplicate=%d cancelled_ran=%d", kept_ok, kept_missing, duplicate,
           cancelled_ran);
  ESP_LOGI(TAG, "Concurrent cancel test finished");
}

}  // namespace esphome::scheduler_concurrent_cancel_component
