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

/// Complete messages, oldest first. push() and take() run under the caller's lock; empty() and size() need none
class MQTTMessageQueue {
 public:
  MQTTMessageQueue() = default;
  MQTTMessageQueue(const MQTTMessageQueue &) = delete;  // tail_ points into this object
  MQTTMessageQueue &operator=(const MQTTMessageQueue &) = delete;

  void push(MQTTPendingMessage *message) {
    __atomic_store_n(this->tail_, message, __ATOMIC_RELEASE);  // may be head_, which empty() reads unlocked
    this->tail_ = &message->next;
    __atomic_store_n(&this->size_, static_cast<uint8_t>(this->size_ + 1), __ATOMIC_RELAXED);
  }
  /// Detaches the whole list; walk it through next and destroy each message
  MQTTPendingMessage *take() {
    MQTTPendingMessage *head = this->head_;
    __atomic_store_n(&this->head_, nullptr, __ATOMIC_RELAXED);
    this->tail_ = &this->head_;
    __atomic_store_n(&this->size_, static_cast<uint8_t>(0), __ATOMIC_RELAXED);
    return head;
  }
  bool empty() const { return __atomic_load_n(&this->head_, __ATOMIC_ACQUIRE) == nullptr; }
  /// Messages queued since the last take()
  uint8_t size() const { return __atomic_load_n(&this->size_, __ATOMIC_RELAXED); }

 protected:
  MQTTPendingMessage *head_{nullptr};
  MQTTPendingMessage **tail_{&this->head_};
  uint8_t size_{0};
};

}  // namespace esphome::mqtt
