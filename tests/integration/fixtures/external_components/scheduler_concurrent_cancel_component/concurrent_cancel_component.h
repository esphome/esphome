#pragma once

#include "esphome/core/component.h"
#include <array>
#include <atomic>
#include <thread>
#include <vector>

namespace esphome::scheduler_concurrent_cancel_component {

class SchedulerConcurrentCancelComponent : public Component {
 public:
  static constexpr int NUM_THREADS = 4;
  static constexpr int TIMEOUTS_PER_THREAD = 200;
  static constexpr int TOTAL = NUM_THREADS * TIMEOUTS_PER_THREAD;

  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void run_concurrent_cancel_test();

 private:
  void check_results_();

  std::vector<std::thread> threads_;
  std::atomic<int> threads_done_{0};
  std::array<std::atomic<uint8_t>, TOTAL> executions_{};
  bool running_{false};
};

}  // namespace esphome::scheduler_concurrent_cancel_component
