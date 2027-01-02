#pragma once

#include <cstdint>

namespace esphome::zigbee {

/// Numbers the Zigbee events in the order the stack queued them. The stack writes an attribute before it queues the
/// event, so an event numbered at or before the count a local write saw carries a value that write overwrote.
class ZigbeeEventOrder {
 public:
  /// On the Zigbee task with the stack lock held, for each event pushed to the queue.
  void queued() { ++this->queued_; }
  /// Events queued so far; read with the stack lock held, at the write.
  uint32_t queued_count() const { return this->queued_; }
  /// On the main loop, for each event taken from the queue; returns its number.
  uint32_t handled() { return ++this->handled_; }
  /// The number of the event being handled.
  uint32_t current() const { return this->handled_; }
  /// Events are queued that the main loop has not taken yet; read with the stack lock held. A wait on this is short:
  /// the loop drains the whole queue every pass, and the stack posts a fade step only about every 100 ms.
  bool waiting() const { return this->queued_ != this->handled_; }

 protected:
  uint32_t queued_{0};
  uint32_t handled_{0};
};

/// True when event number `event` was queued before a write that saw `write` events queued. Wraps safely.
inline bool queued_before_write(uint32_t event, uint32_t write) { return static_cast<int32_t>(event - write) <= 0; }

}  // namespace esphome::zigbee
