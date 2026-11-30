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

/// Addresses that failed at FAST twice in a row and now open with MEDIUM; the oldest is replaced when full.
class RelaxedConnParams {
 public:
  static constexpr uint8_t MAX_ADDRESSES = 4;

  bool use_relaxed(uint64_t address) const;
  /// Decided by the mode the attempt opened with, not by the table.
  RelaxedStep establish_failed(uint64_t address, bool opened_relaxed);
  /// A FAST link came up: forgets a single earlier failure. Relaxed entries stay.
  void fast_connected(uint64_t address);
  /// A MEDIUM attempt that ended before discovery finished clears its entry; returns true when one was cleared.
  bool discovery_ended_early(uint64_t address, bool opened_relaxed);

 protected:
  int8_t find_(uint64_t address) const;
  bool remove_(uint64_t address);
  void erase_(uint8_t index);

  static constexpr uint64_t RELAXED_FLAG = 1ULL << 63;  // addresses are 48 bits

  std::array<uint64_t, MAX_ADDRESSES> entries_{};  // address, with RELAXED_FLAG once it opens with MEDIUM
  uint8_t count_{0};
};

}  // namespace esphome::bluetooth_connection
