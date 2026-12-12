#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#include "esphome/core/string_ref.h"

namespace esphome::mqtt {

/// A received message: this header, then the topic, '\0', the payload and '\0', all in one allocation
struct MQTTPendingMessage {
  MQTTPendingMessage *next;
  uint16_t topic_len;    // MQTT topics are at most 65535 bytes
  uint16_t payload_len;  // at most MQTT_MAX_PAYLOAD_SIZE

  char *topic() { return reinterpret_cast<char *>(this + 1); }
  char *payload() { return this->topic() + this->topic_len + 1; }

  /// Copies the topic in and terminates both views; the caller fills the payload. nullptr when out of memory
  static MQTTPendingMessage *create(StringRef topic, size_t payload_len) {
    // malloc, not new: in a burst the heap can run out, and dropping one message beats resetting the device
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
    void *raw = malloc(sizeof(MQTTPendingMessage) + topic.size() + 1 + payload_len + 1);
    if (raw == nullptr)
      return nullptr;
    auto *message =
        new (raw) MQTTPendingMessage{nullptr, static_cast<uint16_t>(topic.size()), static_cast<uint16_t>(payload_len)};
    memcpy(message->topic(), topic.c_str(), topic.size());
    message->topic()[topic.size()] = '\0';
    message->payload()[payload_len] = '\0';
    return message;
  }
  static void destroy(MQTTPendingMessage *message) { free(message); }  // NOLINT(cppcoreguidelines-no-malloc)
};

/// Complete messages, oldest first, plus a count of dropped ones. Everything but size() and has_work() runs under
/// the caller's lock; those two are read unlocked by loop() and are atomic for that.
class MQTTMessageQueue {
 public:
  /// At most this many messages are alive; matches the ESP32 backend's inbound event pool (MQTT_EVENT_POOL_SIZE)
  static constexpr uint8_t MAX_MESSAGES = 31;

  MQTTMessageQueue() = default;
  MQTTMessageQueue(const MQTTMessageQueue &) = delete;  // tail_ points into this object
  MQTTMessageQueue &operator=(const MQTTMessageQueue &) = delete;

  /// Takes a slot for a message about to be allocated; false when MAX_MESSAGES are alive, so the message is dropped.
  /// The slot stays taken until release(), whether the message is queued, abandoned or freed after dispatch.
  bool reserve() {
    if (this->size_ >= MAX_MESSAGES)
      return false;
    __atomic_store_n(&this->size_, static_cast<uint8_t>(this->size_ + 1), __ATOMIC_RELAXED);
    return true;
  }
  /// Queues a message whose slot is reserved; returns true when the list was empty, so the caller wakes loop()
  bool push(MQTTPendingMessage *message) {
    *this->tail_ = message;
    this->tail_ = &message->next;
    return this->head_ == message;
  }
  /// Detaches the whole list; walk it through next, destroy each message, then release() the count
  MQTTPendingMessage *take() {
    MQTTPendingMessage *head = this->head_;
    this->head_ = nullptr;
    this->tail_ = &this->head_;
    return head;
  }
  /// Gives back reserved slots, once their messages are freed or abandoned
  void release(uint8_t count) {
    __atomic_store_n(&this->size_, static_cast<uint8_t>(this->size_ - count), __ATOMIC_RELAXED);
  }
  /// Messages alive: being received, waiting or being dispatched; never more than MAX_MESSAGES
  uint8_t size() const { return __atomic_load_n(&this->size_, __ATOMIC_RELAXED); }

  void count_drop() { __atomic_store_n(&this->dropped_, static_cast<uint16_t>(this->dropped_ + 1), __ATOMIC_RELAXED); }
  uint16_t take_drops() {
    const uint16_t dropped = this->dropped_;
    __atomic_store_n(&this->dropped_, static_cast<uint16_t>(0), __ATOMIC_RELAXED);
    return dropped;
  }
  /// Waiting messages or drops to report; a hint read without the lock
  bool has_work() const {
    return __atomic_load_n(&this->size_, __ATOMIC_RELAXED) != 0 ||
           __atomic_load_n(&this->dropped_, __ATOMIC_RELAXED) != 0;
  }

 protected:
  MQTTPendingMessage *head_{nullptr};
  MQTTPendingMessage **tail_{&this->head_};
  uint8_t size_{0};
  uint16_t dropped_{0};
};

}  // namespace esphome::mqtt
