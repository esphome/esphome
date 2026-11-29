#pragma once

#include <array>
#include <cstdint>

namespace esphome::bluetooth_connection {

/// Addresses whose uncached connects open with the MEDIUM parameters instead of FAST: some peripherals never answer a
/// request at 7.5 ms (HCI 0x3e) but connect at 8.75 ms. Shared by all connection slots, since a retry can land on
/// another slot. Entries keep insertion order and the oldest is replaced when full.
class RelaxedConnParams {
 public:
  static constexpr uint8_t MAX_ADDRESSES = 4;

  bool contains(uint64_t address) const { return this->find_(address) >= 0; }
  /// An attempt failed to establish. Adds the address, or removes it when that attempt was already relaxed.
  /// Returns true when the next attempt is relaxed.
  bool establish_failed(uint64_t address);
  /// Returns true when the address was in the table.
  bool remove(uint64_t address);

 protected:
  int8_t find_(uint64_t address) const;
  void erase_(uint8_t index);

  std::array<uint64_t, MAX_ADDRESSES> addresses_{};
  uint8_t count_{0};
};

}  // namespace esphome::bluetooth_connection
