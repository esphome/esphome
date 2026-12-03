#pragma once

#include "esphome/core/component.h"
#include <atomic>
#include <thread>

namespace esphome::scheduler_debug_test_component {

class SchedulerDebugTestComponent final : public Component {
 public:
  void setup() override;
  void loop() override;

  // Cancels and re-adds timeouts from another thread across several debug dumps
  void run_dump_cancel();
  // Schedules a timeout from a raw log callback on scheduler lines; the scheduler's mutex is not
  // recursive, so this hangs if a line is logged with the lock held
  void run_log_reentry();

 protected:
  void on_log_(const char *tag, const char *message);
  void finish_dump_cancel_();
  void report_log_reentry_();

  std::thread worker_;
  std::atomic<bool> worker_done_{false};
  std::atomic<uint32_t> attempts_{0};
  std::atomic<uint32_t> cancel_failed_{0};
  std::atomic<uint32_t> executed_{0};
  // The dump-cancel worker logs scheduler lines from its own thread
  std::atomic<bool> reentry_armed_{false};
  uint32_t create_reactions_{0};
  uint32_t recycle_reactions_{0};
  uint32_t trim_reactions_{0};
  uint32_t reentry_fired_{0};
  bool dump_cancel_running_{false};
};

}  // namespace esphome::scheduler_debug_test_component
