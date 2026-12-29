#pragma once

// Only this suite's test takes the double: a combined build has the real header on the same path.
#ifndef TFLITE_HTTP_RUNTIME_TEST_DOUBLES
#include_next "esphome/core/static_task.h"
#else

#include <pthread.h>

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace esphome::tflite_http_runtime_testing {

struct TaskState {
  std::mutex mutex;
  std::condition_variable changed;
  bool notified{false};
  bool deleted{false};
};
inline thread_local TaskState *current_task = nullptr;
inline bool create_succeeds = true;

inline void wait_for_notification(bool can_be_notified) {
  TaskState *task = current_task;
  std::unique_lock lock(task->mutex);
  task->changed.wait(lock, [&] { return task->deleted || (can_be_notified && task->notified); });
  if (task->deleted) {
    lock.unlock();
    pthread_exit(nullptr);  // FreeRTOS would just drop the task, but a thread has to end
  }
  task->notified = false;
}

}  // namespace esphome::tflite_http_runtime_testing

using TaskHandle_t = esphome::tflite_http_runtime_testing::TaskState *;
using UBaseType_t = unsigned int;
static constexpr int pdTRUE = 1;                        // NOLINT(readability-identifier-naming)
static constexpr uint32_t portMAX_DELAY = 0xFFFFFFFFU;  // NOLINT(readability-identifier-naming)

inline void xTaskNotifyGive(TaskHandle_t task) {
  const std::lock_guard lock(task->mutex);
  task->notified = true;
  task->changed.notify_one();
}
inline void ulTaskNotifyTake(int /*clear*/, uint32_t /*ticks*/) {
  esphome::tflite_http_runtime_testing::wait_for_notification(true);
}
inline void vTaskSuspend(TaskHandle_t /*task*/) { esphome::tflite_http_runtime_testing::wait_for_notification(false); }
inline UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t /*task*/) { return 1024; }

namespace esphome {

/// Runs the task on a thread. The first deallocate() fails, as when the task is still switched out on another core.
class StaticTask {
 public:
  ~StaticTask() {
    while (!this->deallocate()) {
    }
  }
  bool is_created() const { return this->state_ != nullptr; }
  TaskHandle_t get_handle() const { return this->state_.get(); }
  bool create(void (*function)(void *), const char * /*name*/, uint32_t /*stack_size*/, void *param,
              UBaseType_t /*priority*/, bool /*use_psram*/) {
    if (!tflite_http_runtime_testing::create_succeeds)
      return false;
    this->state_ = std::make_unique<tflite_http_runtime_testing::TaskState>();
    this->busy_ = true;
    this->thread_ = std::thread([function, param, state = this->state_.get()] {
      tflite_http_runtime_testing::current_task = state;
      function(param);
    });
    return true;
  }
  bool deallocate() {
    if (!this->is_created())
      return true;
    if (this->busy_) {
      this->busy_ = false;
      return false;
    }
    {
      const std::lock_guard lock(this->state_->mutex);
      this->state_->deleted = true;
      this->state_->changed.notify_one();
    }
    this->thread_.join();
    this->state_.reset();
    return true;
  }

 protected:
  std::unique_ptr<tflite_http_runtime_testing::TaskState> state_;
  std::thread thread_;
  bool busy_{false};
};

}  // namespace esphome

#endif  // TFLITE_HTTP_RUNTIME_TEST_DOUBLES
