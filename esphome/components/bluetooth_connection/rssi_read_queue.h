#pragma once

#include <cstdint>

namespace esphome::bluetooth_connection {

/// Runs the RSSI reads of all connections one at a time, as Bluedroid drops a read while another one is pending.
class RssiReadQueue {
 public:
  static constexpr uint8_t MAX_SLOTS = 16;
  static constexpr uint8_t NO_SLOT = 0xFF;
  // A failed read reports no usable address, so only this timeout ends it.
  static constexpr uint32_t READ_TIMEOUT_MS = 3000;

  void request(uint8_t slot) {
    // The reply to the read in progress answers this request too.
    if (this->reading_ == slot && this->reply_owed_)
      return;
    this->requested_ |= 1U << slot;
  }
  /// The slot to read now, or NO_SLOT when nothing waits or a read is in progress.
  uint8_t start_next(uint32_t now) {
    if (this->reading_ != NO_SLOT || this->requested_ == 0)
      return NO_SLOT;
    this->reading_ = __builtin_ctz(this->requested_);
    this->requested_ &= ~(1U << this->reading_);
    this->reply_owed_ = true;
    this->read_start_ = now;
    return this->reading_;
  }
  /// The slot whose read got no reply in time, or NO_SLOT. The caller ends it with finish().
  uint8_t timed_out(uint32_t now) const {
    return this->reading_ != NO_SLOT && now - this->read_start_ >= READ_TIMEOUT_MS ? this->reading_ : NO_SLOT;
  }
  /// Ends the read of this slot; returns true when the client still waits for it.
  bool finish(uint8_t slot) {
    // A late reply to a read that timed out.
    if (this->reading_ != slot)
      return false;
    this->reading_ = NO_SLOT;
    return this->reply_owed_;
  }
  /// Forgets the requests of this slot. A read in progress still has to end before the next one starts.
  void drop(uint8_t slot) {
    this->requested_ &= ~(1U << slot);
    if (this->reading_ == slot)
      this->reply_owed_ = false;
  }
  void drop_all() {
    this->requested_ = 0;
    this->reply_owed_ = false;
  }

 protected:
  uint32_t read_start_{0};
  uint16_t requested_{0};  // One bit per slot
  uint8_t reading_{NO_SLOT};
  bool reply_owed_{false};
};

}  // namespace esphome::bluetooth_connection
