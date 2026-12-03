#pragma once

#include "esphome/core/component.h"
#include <atomic>
#include <thread>

namespace esphome::scheduler_debug_dump_cancel_component {

class SchedulerDebugDumpCancelComponent : public Component {
 public:
  void loop() override;

  void run_test();

 protected:
  void finish_();

  std::thread worker_;
  std::atomic<bool> worker_done_{false};
  std::atomic<uint32_t> attempts_{0};
  std::atomic<uint32_t> cancel_failed_{0};
  std::atomic<uint32_t> executed_{0};
  bool running_{false};
};

}  // namespace esphome::scheduler_debug_dump_cancel_component
