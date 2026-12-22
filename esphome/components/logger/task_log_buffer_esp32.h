#pragma once

#ifdef USE_ESP32

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#ifdef USE_ESPHOME_TASK_LOG_BUFFER
#include <cstddef>
#include <cstring>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "task_log_message.h"

namespace esphome::logger {

/**
 * @brief Task log buffer for ESP32 platform using FreeRTOS ring buffer.
 *
 * Threading Model: Multi-Producer Single-Consumer (MPSC)
 * - Multiple FreeRTOS tasks can safely call send_message_thread_safe() concurrently
 * - Only the main loop task calls borrow_message_main_loop() and release_message_main_loop()
 *
 * This uses the FreeRTOS ring buffer (RINGBUF_TYPE_NOSPLIT); each message is stored contiguously.
 * Writers hold writer_lock_ from acquire to complete: a no-split ring buffer can hand the reader an
 * item that is still being written when items complete out of order across the wrap (ESP-IDF bug).
 *
 * Design:
 * - Variable-size messages with header + text stored contiguously
 * - The ring buffer synchronizes the reader with writers; writer_lock_ orders the writers
 * - Atomic counter for fast has_messages() check without ring buffer lock
 */
class TaskLogBuffer {
 public:
  using LogMessage = TaskLogMessage;

  TaskLogBuffer();
  // No destructor: Logger is never destroyed

  // NOT thread-safe - borrow a message from the ring buffer, only call from main loop
  bool borrow_message_main_loop(LogMessage *&message, uint16_t &text_length);

  // NOT thread-safe - release a message buffer and update the counter, only call from main loop
  void release_message_main_loop();

  // Thread-safe - send a message to the ring buffer from any thread
  bool send_message_thread_safe(uint8_t level, const char *tag, uint16_t line, const char *thread_name,
                                const char *format, va_list args);

  // Check if there are messages ready to be processed using an atomic counter for performance
  inline bool HOT has_messages() const {
    return message_counter_.load(std::memory_order_relaxed) != last_processed_counter_;
  }

  // Get the total buffer size in bytes
  static constexpr size_t size() { return ESPHOME_TASK_LOG_BUFFER_SIZE; }

 private:
  static constexpr uint32_t WRITER_LOCK_TIMEOUT_MS = 50;

  bool send_locked_(uint8_t level, const char *tag, uint16_t line, const char *thread_name, const char *format,
                    va_list args, uint16_t text_length);

  // xRingbufferCreateStatic() returns the static structure itself as the handle; it only
  // returns NULL for a no-split size that is unaligned or under two item headers
  static_assert(ESPHOME_TASK_LOG_BUFFER_SIZE % 4 == 0, "task_log_buffer_size must be a multiple of 4");
  RingbufHandle_t handle_() { return &this->structure_; }
  // xSemaphoreCreateMutexStatic() returns the static structure itself as the handle
  SemaphoreHandle_t writer_lock_() { return reinterpret_cast<SemaphoreHandle_t>(&this->writer_lock_structure_); }

  StaticRingbuffer_t structure_;                   // Static structure for the ring buffer
  StaticSemaphore_t writer_lock_structure_;        // Serializes writers so items complete in order
  uint8_t storage_[ESPHOME_TASK_LOG_BUFFER_SIZE];  // Embedded in Logger (no separate heap allocation)

  // Atomic counter for message tracking (only differences matter)
  std::atomic<uint16_t> message_counter_{0};    // Incremented when messages are committed
  mutable uint16_t last_processed_counter_{0};  // Tracks last processed message
  void *current_token_{nullptr};
};

}  // namespace esphome::logger

#endif  // USE_ESPHOME_TASK_LOG_BUFFER
#endif  // USE_ESP32
