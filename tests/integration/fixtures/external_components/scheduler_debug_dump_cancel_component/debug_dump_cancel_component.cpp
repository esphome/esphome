#include "debug_dump_cancel_component.h"
#include "esphome/core/log.h"
#include <chrono>

namespace esphome::scheduler_debug_dump_cancel_component {

static const char *const TAG = "debug_dump_cancel";

// Enough pending timeouts that each debug_scheduler dump (every 2 s) logs for a while
static constexpr uint32_t NUM_ITEMS = 2000;
// Never due during the test, so every cancel must find its item
static constexpr uint32_t TIMEOUT_MS = 60000;
// Long enough to span several dumps
static constexpr auto RUN_TIME = std::chrono::milliseconds(7000);

void SchedulerDebugDumpCancelComponent::run_test() {
  for (uint32_t id = 0; id < NUM_ITEMS; id++)
    this->set_timeout(id, TIMEOUT_MS, [this]() { this->executed_.fetch_add(1); });

  this->running_ = true;
  // Cancel and re-add each id from another thread; a pending timeout is always in the heap or
  // to_add_, so a failed cancel means the item was hidden from the search
  this->worker_ = std::thread([this]() {
    const auto end = std::chrono::steady_clock::now() + RUN_TIME;
    uint32_t id = 0;
    while (std::chrono::steady_clock::now() < end) {
      this->attempts_.fetch_add(1);
      if (!this->cancel_timeout(id))
        this->cancel_failed_.fetch_add(1);
      this->set_timeout(id, TIMEOUT_MS, [this]() { this->executed_.fetch_add(1); });
      id = (id + 1) % NUM_ITEMS;
      // Slow enough that the next target was re-added long ago and sits in the heap, not in to_add_
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    this->worker_done_ = true;
  });
}

void SchedulerDebugDumpCancelComponent::loop() {
  if (!this->running_ || !this->worker_done_)
    return;
  this->finish_();
}

void SchedulerDebugDumpCancelComponent::finish_() {
  this->worker_.join();
  this->running_ = false;
  for (uint32_t id = 0; id < NUM_ITEMS; id++)
    this->cancel_timeout(id);
  ESP_LOGI(TAG, "Result: attempts=%" PRIu32 " cancel_failed=%" PRIu32 " executed=%" PRIu32, this->attempts_.load(),
           this->cancel_failed_.load(), this->executed_.load());
}

}  // namespace esphome::scheduler_debug_dump_cancel_component
