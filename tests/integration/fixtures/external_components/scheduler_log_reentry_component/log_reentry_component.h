#pragma once

#include "esphome/core/component.h"

namespace esphome::scheduler_log_reentry_component {

enum class ReentryPhase : uint8_t {
  REENTRY_PHASE_NONE,
  REENTRY_PHASE_CREATE,
  REENTRY_PHASE_RECYCLE,
  REENTRY_PHASE_TRIM,
};

// Schedules a timeout from a raw log callback whenever the scheduler logs a line of the armed phase.
// The scheduler's mutex is not recursive, so this hangs if the line is logged with the lock held.
class SchedulerLogReentryComponent final : public Component {
 public:
  void setup() override;

  void run_create();
  void run_recycle();
  void run_trim();

 protected:
  void on_log_(const char *tag, const char *message);
  void start_(ReentryPhase phase);
  void report_();

  uint32_t reacted_{0};
  uint32_t fired_{0};
  ReentryPhase phase_{ReentryPhase::REENTRY_PHASE_NONE};
};

}  // namespace esphome::scheduler_log_reentry_component
