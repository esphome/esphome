#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

#include "esphome/core/helpers.h"
#include "esphome/core/word_access.h"

namespace esphome::mqtt {

enum MqttQueueTypeT : uint8_t {
  MQTT_QUEUE_TYPE_SUBSCRIBE = 0,
  MQTT_QUEUE_TYPE_UNSUBSCRIBE,
  MQTT_QUEUE_TYPE_PUBLISH,
};

/// A queued operation. Trivial and whole words, so it can be copied in and out of 32-bit-only memory.
struct QueuedOperation {
  char *data;  // One heap block: the topic, its terminator, then the payload
  uint16_t payload_len;
  MqttQueueTypeT type;
  uint8_t qos : 2;  // QoS only needs values 0-2
  uint8_t retain : 1;

  const char *topic() const { return this->data; }
  /// nullptr when there is no payload.
  const char *payload() const { return this->payload_len == 0 ? nullptr : this->data + strlen(this->data) + 1; }

  /// Copy topic and payload to the heap; false if they do not fit.
  bool set_data(const char *topic, const char *payload, size_t len) {
    if (payload == nullptr)
      len = 0;
    if (len > std::numeric_limits<uint16_t>::max())
      return false;
    const size_t topic_len = strlen(topic) + 1;
    // Default flags: external RAM first, then internal
    this->data = RAMAllocator<char>().allocate(topic_len + len);
    if (this->data == nullptr)
      return false;
    memcpy(this->data, topic, topic_len);
    if (len != 0)
      memcpy(this->data + topic_len, payload, len);
    this->payload_len = static_cast<uint16_t>(len);
    return true;
  }

  void release() const { RAMAllocator<char>().deallocate(this->data, 0); }
};

/// Ring written by the main loop and read by the MQTT task; one of the SLOTS stays empty. The buffer from code
/// generation may be 32-bit-only memory or PSRAM, so only the indices, which are atomic, live in this object.
template<uint8_t SLOTS> class OperationQueue {
  static constexpr size_t OPERATION_WORDS = sizeof(QueuedOperation) / sizeof(uint32_t);
  static_assert(std::is_trivially_copyable_v<QueuedOperation> && sizeof(QueuedOperation) % sizeof(uint32_t) == 0);
#ifdef USE_ESP32
  static_assert(OPERATION_WORDS == 2, "QUEUED_OPERATION_WORDS in __init__.py sizes the buffer");
#endif

 public:
  static constexpr size_t BUFFER_WORDS = SLOTS * OPERATION_WORDS;

  void set_buffer(uint32_t *buffer) { this->buffer_ = buffer; }
  bool has_buffer() const { return this->buffer_ != nullptr; }

  /// Producer only.
  bool full() const {
    return next_index(this->tail_.load(std::memory_order_relaxed)) == this->head_.load(std::memory_order_acquire);
  }
  /// Producer only, and only when not full().
  void push(const QueuedOperation &operation) {
    const uint8_t tail = this->tail_.load(std::memory_order_relaxed);
    word_copy(this->slot_(tail), &operation, OPERATION_WORDS);
    this->tail_.store(next_index(tail), std::memory_order_release);
  }
  /// Consumer only: move the oldest operation out; false when empty.
  bool pop(QueuedOperation &operation) {
    const uint8_t head = this->head_.load(std::memory_order_relaxed);
    if (head == this->tail_.load(std::memory_order_acquire))
      return false;
    word_copy(&operation, this->slot_(head), OPERATION_WORDS);
    this->head_.store(next_index(head), std::memory_order_release);
    return true;
  }

 protected:
  static constexpr uint8_t next_index(uint8_t index) { return index == SLOTS - 1 ? 0 : index + 1; }
  uint32_t *slot_(uint8_t index) const { return this->buffer_ + index * OPERATION_WORDS; }

  uint32_t *buffer_{nullptr};
  std::atomic<uint8_t> head_{0};
  std::atomic<uint8_t> tail_{0};
};

}  // namespace esphome::mqtt
