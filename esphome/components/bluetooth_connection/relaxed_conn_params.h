#pragma once

#include <array>
#include <cstdint>

namespace esphome::bluetooth_connection {

/// Addresses that failed at FAST twice in a row and now open with MEDIUM; the oldest is replaced when full.
class RelaxedConnParams {
 public:
  static constexpr uint8_t MAX_ADDRESSES = 4;

  bool use_relaxed(uint64_t address) {
    uint64_t *entry = this->find_(address);
    return entry != nullptr && (*entry & RELAXED_FLAG) != 0;
  }
  /// A FAST attempt failed; returns true when it was the second in a row.
  bool fast_failed(uint64_t address) {
    uint64_t *entry = this->find_(address);
    if (entry != nullptr && *entry != 0) {
      *entry |= RELAXED_FLAG;
      return true;
    }
    if (entry == nullptr) {
      this->erase_(this->entries_.data());
      entry = &this->entries_.back();
    }
    *entry = address;
    return false;
  }
  /// A FAST link came up: forgets a single earlier failure. Relaxed entries stay.
  void fast_connected(uint64_t address) {
    uint64_t *entry = this->find_(address);
    if (entry != nullptr && *entry != 0 && (*entry & RELAXED_FLAG) == 0)
      this->erase_(entry);
  }
  /// Returns true when an entry was removed.
  bool forget(uint64_t address) {
    uint64_t *entry = this->find_(address);
    if (entry == nullptr || *entry == 0)
      return false;
    this->erase_(entry);
    return true;
  }

 protected:
  // The matching entry, else the first free one; nullptr when full without a match
  uint64_t *find_(uint64_t address) {
    for (uint64_t &entry : this->entries_) {
      if (entry == 0 || (entry & ~RELAXED_FLAG) == address)
        return &entry;
    }
    return nullptr;
  }
  // Shifts the rest down to keep insertion order for oldest-first eviction
  void erase_(uint64_t *entry) {
    for (uint64_t *last = &this->entries_.back(); entry != last; entry++)
      entry[0] = entry[1];
    this->entries_.back() = 0;
  }

  static constexpr uint64_t RELAXED_FLAG = 1ULL << 63;  // addresses are 48 bits

  // In insertion order; 0 marks the free tail, as no address is 0
  std::array<uint64_t, MAX_ADDRESSES> entries_{};
};

}  // namespace esphome::bluetooth_connection
