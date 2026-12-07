#pragma once

#include "esphome/core/component.h"
#include <atomic>
#include <thread>

namespace esphome::scheduler_debug_test_component {

class SchedulerDebugTestComponent final : public Component {
 public:
  void setup() override;

  // Cancels and re-adds timeouts from another thread across several debug dumps
  void run_dump_cancel();
  // Schedules a timeout from a raw log callback on scheduler lines; the scheduler's mutex is not
  // recursive, so this hangs if a line is logged with the lock held
  void run_log_reentry();

 protected:
  void on_log_(const char *tag, const char *message);

  std::thread worker_;
  std::atomic<uint32_t> attempts_{0};
  std::atomic<uint32_t> cancel_failed_{0};
  uint32_t create_reactions_{0};
  uint32_t recycle_reactions_{0};
  uint32_t trim_reactions_{0};
  uint32_t reentry_fired_{0};
  bool reentry_armed_{false};
};

}  // namespace esphome::scheduler_debug_test_component
