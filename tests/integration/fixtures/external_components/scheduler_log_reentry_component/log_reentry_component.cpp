#include "log_reentry_component.h"
#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include <cstring>

namespace esphome::scheduler_log_reentry_component {

static const char *const TAG = "log_reentry";

static constexpr uint32_t REPORT_TIMEOUT_ID = 0;
// Long enough for every reaction's 1 ms timeout to fire first
static constexpr uint32_t REPORT_DELAY_MS = 200;
// Bounds the chain in the recycle phase, where each reaction's timeout is itself recycled
static constexpr uint32_t MAX_REACTIONS = 5;

void SchedulerLogReentryComponent::setup() {
  logger::global_logger->add_log_callback(
      this, [](void *self, uint8_t /*level*/, const char *tag, const char *message, size_t /*message_len*/) {
        static_cast<SchedulerLogReentryComponent *>(self)->on_log_(tag, message);
      });
}

void SchedulerLogReentryComponent::on_log_(const char *tag, const char *message) {
  if (this->phase_ == ReentryPhase::REENTRY_PHASE_NONE || this->reacted_ >= MAX_REACTIONS ||
      strcmp(tag, "scheduler") != 0)
    return;
  bool match;
  switch (this->phase_) {
    case ReentryPhase::REENTRY_PHASE_CREATE:
      match = strstr(message, "Reused item") != nullptr || strstr(message, "Allocated new item") != nullptr ||
              strstr(message, "set_timeout(") != nullptr;
      break;
    case ReentryPhase::REENTRY_PHASE_RECYCLE:
      match = strstr(message, "Recycled item") != nullptr;
      break;
    case ReentryPhase::REENTRY_PHASE_TRIM:
      match = strstr(message, "Freelist trimmed") != nullptr;
      break;
    case ReentryPhase::REENTRY_PHASE_NONE:
      return;
  }
  if (!match)
    return;
  this->reacted_++;
  this->set_timeout(1, [this]() { this->fired_++; });
}

void SchedulerLogReentryComponent::start_(ReentryPhase phase) {
  this->reacted_ = 0;
  this->fired_ = 0;
  // Scheduled before arming, so this timeout's own lines do not count
  this->set_timeout(REPORT_TIMEOUT_ID, REPORT_DELAY_MS, [this]() { this->report_(); });
  this->phase_ = phase;
}

void SchedulerLogReentryComponent::run_create() {
  this->start_(ReentryPhase::REENTRY_PHASE_CREATE);
  this->set_timeout(1, []() {});
}

void SchedulerLogReentryComponent::run_recycle() {
  // Created unarmed; only its recycle after it fires is reacted to
  this->set_timeout(1, []() {});
  this->start_(ReentryPhase::REENTRY_PHASE_RECYCLE);
}

void SchedulerLogReentryComponent::run_trim() {
  this->start_(ReentryPhase::REENTRY_PHASE_TRIM);
  App.scheduler.trim_freelist();
}

void SchedulerLogReentryComponent::report_() {
  static constexpr const char *PHASE_NAMES[] = {"none", "create", "recycle", "trim"};
  const char *phase = PHASE_NAMES[static_cast<uint8_t>(this->phase_)];
  this->phase_ = ReentryPhase::REENTRY_PHASE_NONE;
  ESP_LOGI(TAG, "Result phase=%s reacted=%" PRIu32 " fired=%" PRIu32, phase, this->reacted_, this->fired_);
}

}  // namespace esphome::scheduler_log_reentry_component
