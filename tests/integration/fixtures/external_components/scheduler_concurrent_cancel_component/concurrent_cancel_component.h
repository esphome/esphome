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
  static constexpr int BATCH = 20;
  static constexpr int TOTAL = NUM_THREADS * TIMEOUTS_PER_THREAD;
  static constexpr int TOTAL_CANCELLED = TOTAL / 2;
  // At least the scheduler's MAX_LOGICALLY_DELETED_ITEMS, so cancelling them forces a full cleanup
  static constexpr int DRAIN = 5;
  // Live timeout due before every cancel target, so they can only be reclaimed by a full cleanup
  static constexpr uint32_t BLOCKER_ID = TOTAL + DRAIN;

  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void run_concurrent_cancel_test();

 private:
  void report_results_();

  std::vector<std::thread> threads_;
  std::array<std::atomic<uint8_t>, TOTAL> executions_{};
  std::atomic<uint32_t> loop_count_{0};
  std::atomic<int> threads_done_{0};
  std::atomic<int> reclaimed_{0};
  std::atomic<int> cancel_failed_{0};
  std::atomic<int> handshake_timeouts_{0};
  std::atomic<int> drain_ran_{0};
  std::atomic<int> blocker_ran_{0};
  uint32_t check_deadline_{0};
  uint32_t drain_loop_count_{0};
  uint8_t state_{0};  // 0 idle, 1 producers running, 2 drain scheduled, 3 waiting for reclaim
};

}  // namespace esphome::scheduler_concurrent_cancel_component
