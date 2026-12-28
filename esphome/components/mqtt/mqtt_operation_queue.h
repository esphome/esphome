#pragma once

#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

#include "esphome/core/helpers.h"
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/word_access.h"

namespace esphome::mqtt {

enum MqttQueueTypeT : uint8_t {
  MQTT_QUEUE_TYPE_SUBSCRIBE = 0,
  MQTT_QUEUE_TYPE_UNSUBSCRIBE,
  MQTT_QUEUE_TYPE_PUBLISH,
};

/// A queued operation. Trivial and whole words, so it can be copied in and out of 32-bit-only memory.
struct QueuedOperation {
  char *topic;
  char *payload;
  uint16_t payload_len;  // MQTT max payload is 64KiB
  MqttQueueTypeT type;
  uint8_t qos : 2;  // QoS only needs values 0-2
  uint8_t retain : 1;

  /// Copy topic and payload to the heap; false if they do not fit.
  bool set_data(const char *topic_str, const char *payload_data, size_t len) {
    if (len > std::numeric_limits<uint16_t>::max())
      return false;
    // Default flags: external RAM first, then internal
    RAMAllocator<char> allocator;
    const size_t topic_len = strlen(topic_str) + 1;
    this->topic = allocator.allocate(topic_len);
    if (this->topic == nullptr)
      return false;
    memcpy(this->topic, topic_str, topic_len);
    this->payload = nullptr;
    this->payload_len = 0;
    if (payload_data == nullptr || len == 0)
      return true;
    this->payload = allocator.allocate(len);
    if (this->payload == nullptr) {
      this->release();
      return false;
    }
    memcpy(this->payload, payload_data, len);
    this->payload_len = static_cast<uint16_t>(len);
    return true;
  }

  void release() const {
    RAMAllocator<char> allocator;
    allocator.deallocate(this->topic, 0);
    allocator.deallocate(this->payload, 0);
  }
};

/// Ring of up to CAPACITY operations, written by the main loop and read by the MQTT task. The buffer from code
/// generation may be 32-bit-only memory or PSRAM, so only the indices, which are atomic, live in this object.
template<uint8_t CAPACITY> class OperationQueue {
  static constexpr size_t OPERATION_WORDS = sizeof(QueuedOperation) / sizeof(uint32_t);
  static_assert(std::is_trivially_copyable_v<QueuedOperation> && sizeof(QueuedOperation) % sizeof(uint32_t) == 0);
  static_assert(CAPACITY < 255, "one slot stays empty");
#ifdef USE_ESP32
  static_assert(OPERATION_WORDS == 3, "QUEUED_OPERATION_WORDS in __init__.py sizes the buffer");
#endif
  static constexpr uint8_t SLOTS = CAPACITY + 1;

 public:
  static constexpr size_t BUFFER_WORDS = SLOTS * OPERATION_WORDS;

  void set_buffer(uint32_t *buffer) { this->buffer_ = buffer; }
  bool has_buffer() const { return this->buffer_ != nullptr; }

  /// Producer: false when full.
  bool push(const QueuedOperation &operation) {
    const uint8_t tail = this->tail_.load(std::memory_order_relaxed);
    const uint8_t next = next_index(tail);
    if (next == this->head_.load(std::memory_order_acquire))
      return false;
    word_copy(this->slot_(tail), &operation, OPERATION_WORDS);
    this->tail_.store(next, std::memory_order_release);
    return true;
  }
  /// Producer: checked before the text is copied.
  bool full() const {
    return next_index(this->tail_.load(std::memory_order_relaxed)) == this->head_.load(std::memory_order_acquire);
  }

  /// Consumer: copy the oldest operation, which keeps its slot until pop(); false when empty.
  bool front(QueuedOperation &operation) const {
    const uint8_t head = this->head_.load(std::memory_order_relaxed);
    if (head == this->tail_.load(std::memory_order_acquire))
      return false;
    word_copy(&operation, this->slot_(head), OPERATION_WORDS);
    return true;
  }
  /// Consumer: free the slot of the operation front() returned.
  void pop() { this->head_.store(next_index(this->head_.load(std::memory_order_relaxed)), std::memory_order_release); }

 protected:
  static constexpr uint8_t next_index(uint8_t index) { return index == SLOTS - 1 ? 0 : index + 1; }
  uint32_t *slot_(uint8_t index) const { return this->buffer_ + index * OPERATION_WORDS; }

  uint32_t *buffer_{nullptr};
  lockfree_internal::AtomicIndex<uint8_t> head_{0};
  lockfree_internal::AtomicIndex<uint8_t> tail_{0};
};

}  // namespace esphome::mqtt
