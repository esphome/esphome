#pragma once

#include <array>
#include <cstdint>

namespace esphome::bluetooth_connection {

/// What a failed establish did to an address's entry.
enum class RelaxedStep : uint8_t {
  RELAXED_STEP_STRIKE,   // first FAST failure: noted, the next attempt is still FAST
  RELAXED_STEP_RELAXED,  // second FAST failure in a row: the next attempt opens with MEDIUM
  RELAXED_STEP_CLEARED,  // failed with MEDIUM too: back to FAST
};

/// Addresses whose uncached connects open with the MEDIUM parameters instead of FAST: some peripherals never answer a
/// request at 7.5 ms (HCI 0x3e) but connect at 8.75 ms. Two failures in a row are needed, as weak signal or a busy
/// radio also causes 0x3e. Shared by all connection slots, since a retry can land on another slot. Entries keep
/// insertion order and the oldest is replaced when full.
class RelaxedConnParams {
 public:
  static constexpr uint8_t MAX_ADDRESSES = 4;

  bool use_relaxed(uint64_t address) const;
  /// The mode the attempt opened with decides, not the table: an entry evicted while a MEDIUM open was in flight
  /// must not turn that failure into a first FAST strike.
  RelaxedStep establish_failed(uint64_t address, bool opened_relaxed);
  /// A FAST link came up: forgets a single earlier failure. Relaxed entries stay.
  void fast_connected(uint64_t address);
  /// Returns true when the address was in the table.
  bool remove(uint64_t address);

 protected:
  int8_t find_(uint64_t address) const;
  void erase_(uint8_t index);

  static constexpr uint64_t RELAXED_FLAG = 1ULL << 63;  // addresses are 48 bits

  std::array<uint64_t, MAX_ADDRESSES> entries_{};  // address, with RELAXED_FLAG once it opens with MEDIUM
  uint8_t count_{0};
};

}  // namespace esphome::bluetooth_connection
