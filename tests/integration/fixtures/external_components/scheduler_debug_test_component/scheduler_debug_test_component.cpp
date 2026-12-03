#include "scheduler_debug_test_component.h"
#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include <chrono>
#include <cstring>

namespace esphome::scheduler_debug_test_component {

static const char *const TAG = "scheduler_debug_test";

// Enough pending timeouts that each debug_scheduler dump (every 2 s) logs for a while
static constexpr uint32_t NUM_ITEMS = 2000;
// Never due during the test, so every cancel must find its item
static constexpr uint32_t TIMEOUT_MS = 60000;
// Long enough to span several dumps
static constexpr auto RUN_TIME = std::chrono::milliseconds(7000);

// Bounds the recycle chain: each reaction's timeout is itself recycled
static constexpr uint32_t MAX_REACTIONS_PER_KIND = 5;
// Long enough for the reactions' 1 ms timeouts to fire first
static constexpr uint32_t REENTRY_STEP_MS = 100;

void SchedulerDebugTestComponent::setup() {
  logger::global_logger->add_log_callback(
      this, [](void *self, uint8_t /*level*/, const char *tag, const char *message, size_t /*message_len*/) {
        static_cast<SchedulerDebugTestComponent *>(self)->on_log_(tag, message);
      });
}

void SchedulerDebugTestComponent::run_dump_cancel() {
  for (uint32_t id = 0; id < NUM_ITEMS; id++)
    this->set_timeout(id, TIMEOUT_MS, [this]() { this->executed_.fetch_add(1); });

  this->dump_cancel_running_ = true;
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

void SchedulerDebugTestComponent::loop() {
  if (!this->dump_cancel_running_ || !this->worker_done_)
    return;
  this->finish_dump_cancel_();
}

void SchedulerDebugTestComponent::finish_dump_cancel_() {
  this->worker_.join();
  this->dump_cancel_running_ = false;
  for (uint32_t id = 0; id < NUM_ITEMS; id++)
    this->cancel_timeout(id);
  ESP_LOGI(TAG, "Result: attempts=%" PRIu32 " cancel_failed=%" PRIu32 " executed=%" PRIu32, this->attempts_.load(),
           this->cancel_failed_.load(), this->executed_.load());
}

void SchedulerDebugTestComponent::on_log_(const char *tag, const char *message) {
  if (!this->reentry_armed_ || strcmp(tag, "scheduler") != 0)
    return;
  uint32_t *reactions;
  if (strstr(message, "Reused item") != nullptr || strstr(message, "Allocated new item") != nullptr ||
      strstr(message, "set_timeout(") != nullptr) {
    reactions = &this->create_reactions_;
  } else if (strstr(message, "Recycled item") != nullptr) {
    reactions = &this->recycle_reactions_;
  } else if (strstr(message, "Freelist trimmed") != nullptr) {
    reactions = &this->trim_reactions_;
  } else {
    return;
  }
  if (*reactions >= MAX_REACTIONS_PER_KIND)
    return;
  (*reactions)++;
  this->set_timeout(1, [this]() { this->reentry_fired_++; });
}

void SchedulerDebugTestComponent::run_log_reentry() {
  this->reentry_armed_ = true;
  // Created, run and recycled: the create and recycle lines
  this->set_timeout(1, []() {});
  this->set_timeout(REENTRY_STEP_MS, [this]() {
    App.scheduler.trim_freelist();
    // The pool is empty now: an "Allocated new item" line
    this->set_timeout(1, []() {});
    this->set_timeout(REENTRY_STEP_MS, [this]() { this->report_log_reentry_(); });
  });
}

void SchedulerDebugTestComponent::report_log_reentry_() {
  this->reentry_armed_ = false;
  ESP_LOGI(TAG, "Reentry: create=%" PRIu32 " recycle=%" PRIu32 " trim=%" PRIu32 " fired=%" PRIu32,
           this->create_reactions_, this->recycle_reactions_, this->trim_reactions_, this->reentry_fired_);
}

}  // namespace esphome::scheduler_debug_test_component
