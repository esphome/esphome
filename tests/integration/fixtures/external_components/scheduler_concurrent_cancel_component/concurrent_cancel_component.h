#pragma once

#include "esphome/core/component.h"
#include <array>
#include <atomic>
#include <thread>
#include <vector>

namespace esphome::scheduler_concurrent_cancel_component {

class SchedulerConcurrentCancelComponent final : public Component {
 public:
  static constexpr int NUM_THREADS = 4;
  static constexpr int TIMEOUTS_PER_THREAD = 200;
  static constexpr int BATCH = 20;
  static constexpr int TOTAL = NUM_THREADS * TIMEOUTS_PER_THREAD;
  static constexpr int TOTAL_CANCELLED = TOTAL / 2;
  static constexpr int BATCHES_PER_THREAD = TIMEOUTS_PER_THREAD / BATCH;
  // One timeout per batch cancels itself while running, so the scheduler's decrement for a removed
  // running item interleaves with the producers' cancels
  static constexpr int SELF_CANCEL = NUM_THREADS * BATCHES_PER_THREAD;
  // At least the scheduler's MAX_LOGICALLY_DELETED_ITEMS, so cancelling them forces a full cleanup
  static constexpr int DRAIN = 5;
  // Live timeout due before every cancel target, so they can only be reclaimed by a full cleanup
  static constexpr uint32_t BLOCKER_ID = TOTAL + DRAIN;
  static constexpr uint32_t SELF_CANCEL_BASE = BLOCKER_ID + 1;
  // Ids for the single-threaded decrement check, which runs after the concurrent test
  static constexpr uint32_t DEC_BASE = SELF_CANCEL_BASE + SELF_CANCEL;
  static constexpr int DEC_TARGETS = 5;  // the scheduler's MAX_LOGICALLY_DELETED_ITEMS
  static constexpr uint32_t DEC_BLOCKER_ID = DEC_BASE;
  static constexpr uint32_t DEC_SELF_ID = DEC_BASE + 1;
  static constexpr uint32_t DEC_RESET_BASE = DEC_BASE + 2;
  static constexpr uint32_t DEC_TARGET_BASE = DEC_RESET_BASE + DEC_TARGETS;
  // Defer test: each thread's second-to-last item holds the drain until the thread has deferred its
  // last one, so the last defer() lands while the main loop is draining the queue
  static constexpr int DEFER_THREADS = 4;
  static constexpr int DEFERS_PER_THREAD = 500;
  static constexpr int DEFER_TOTAL = DEFER_THREADS * DEFERS_PER_THREAD;

  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void run_concurrent_cancel_test();
  void run_decrement_test();
  void run_defer_test();

 private:
  void report_results_();
  void decrement_step_(uint32_t loop_count, uint32_t now);
  void schedule_dec_targets_(uint32_t base, std::atomic<int> *reclaimed);
  void cancel_dec_targets_(uint32_t first, uint32_t last);
  void join_threads_();
  void defer_producer_(int t);
  void hold_drain_(int t, int idx, int until);
  void defer_step_(uint32_t now);
  template<typename T> void wait_for_(const std::atomic<T> &value, int target);

  std::vector<std::thread> threads_;
  std::array<std::atomic<uint8_t>, TOTAL> executions_{};
  std::array<std::atomic<uint8_t>, SELF_CANCEL> self_started_{};
  std::atomic<uint32_t> loop_count_{0};
  std::atomic<int> threads_done_{0};
  std::atomic<int> reclaimed_{0};
  std::atomic<int> cancel_failed_{0};
  std::atomic<int> handshake_timeouts_{0};
  std::atomic<int> drain_ran_{0};
  std::atomic<int> blocker_ran_{0};
  std::atomic<int> self_cancelled_{0};
  int pre_drain_reclaimed_{0};
  uint32_t check_deadline_{0};
  uint32_t drain_loop_count_{0};
  uint8_t state_{0};  // 0 idle, 1 producers running, 2 settling, 3 drain scheduled, 4 waiting for reclaim

  std::atomic<int> dec_reset_reclaimed_{0};
  std::atomic<int> dec_reclaimed_{0};
  int dec_self_cancelled_{0};
  int dec_early_reclaimed_{-1};
  int dec_cancel_failed_{0};
  uint32_t dec_loop_count_{0};
  uint32_t dec_deadline_{0};
  // 0 idle, 1 reset items scheduled, 2 waiting for reset cleanup, 3 self-cancel and targets scheduled,
  // 4 four targets cancelled, 5 fifth target cancelled
  uint8_t dec_state_{0};

  std::array<std::atomic<uint8_t>, DEFER_TOTAL> defer_runs_{};
  std::array<std::atomic<int>, DEFER_THREADS> defer_pushed_{};
  std::atomic<int> defer_threads_done_{0};
  uint32_t defer_deadline_{0};
  bool defer_running_{false};
};

}  // namespace esphome::scheduler_concurrent_cancel_component
