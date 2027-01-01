#pragma once

#include "esphome/core/helpers.h"

// ESP_PLATFORM is set by ESP-IDF builds, which have the FreeRTOS static semaphore API. Every other build, such as host
// tests, falls back to the core Mutex.
#ifdef ESP_PLATFORM
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#endif

namespace esphome::tflite_invoke_lock {

namespace internal {
#ifdef ESP_PLATFORM
/// A mutex in static storage. The first inference creates it, when the models may have left too little heap for
/// a dynamically allocated one.
class InvokeMutex {
 public:
  InvokeMutex() : handle_(xSemaphoreCreateMutexStatic(&this->storage_)) {}
  InvokeMutex(const InvokeMutex &) = delete;
  InvokeMutex &operator=(const InvokeMutex &) = delete;

  void lock() { xSemaphoreTake(this->handle_, portMAX_DELAY); }
  bool try_lock() { return xSemaphoreTake(this->handle_, 0) == pdTRUE; }
  void unlock() { xSemaphoreGive(this->handle_); }

 private:
  StaticSemaphore_t storage_{};
  SemaphoreHandle_t handle_;
};
#else
using InvokeMutex = Mutex;
#endif

/// The one lock of the firmware. A function static, so it exists before its first use.
inline InvokeMutex &invoke_mutex() {
  static InvokeMutex mutex;
  return mutex;
}
/// Set on the task that holds invoke_mutex().
inline bool &holds_invoke_mutex() {
  static thread_local bool holds = false;
  return holds;
}
}  // namespace internal

/// @brief Hold this around every tflite::MicroInterpreter::Invoke().
///
/// The optimized ESP-NN kernels keep their scratch buffers in globals, so only one interpreter may invoke at a
/// time. The constructor waits while another task is invoking, unless it is told not to wait. It does not wait when the
/// calling task already invokes, for example from a log emitted by a kernel: acquired() is then false and the model
/// must not run.
class InvokeLock {
 public:
  /// With wait false the constructor takes the lock only if it is free, so a task that must keep servicing its
  /// watchdog, such as the main task, does not wait for a long inference or parameter sweep on another task.
  explicit InvokeLock(bool wait = true) : acquired_(!held_by_current_task()) {
    if (!this->acquired_)
      return;
    if (wait) {
      internal::invoke_mutex().lock();
    } else if (!internal::invoke_mutex().try_lock()) {
      this->acquired_ = false;
    }
    if (this->acquired_)
      internal::holds_invoke_mutex() = true;
  }
  ~InvokeLock() {
    if (!this->acquired_)
      return;
    internal::holds_invoke_mutex() = false;
    internal::invoke_mutex().unlock();
  }
  InvokeLock(const InvokeLock &) = delete;
  InvokeLock &operator=(const InvokeLock &) = delete;

  bool acquired() const { return this->acquired_; }

  /// True while the calling task is invoking a model. Such a task must not block on another model's lock, whose
  /// owner may be waiting for this one.
  static bool held_by_current_task() { return internal::holds_invoke_mutex(); }

 private:
  bool acquired_;
};

}  // namespace esphome::tflite_invoke_lock
