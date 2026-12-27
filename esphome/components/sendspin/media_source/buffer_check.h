#pragma once

#include <cstdint>

namespace esphome::sendspin_ {

/// Bytes of PCM audio in `ms` milliseconds of the given format.
inline constexpr uint32_t pcm_buffer_bytes(uint32_t sample_rate, uint8_t channels, uint8_t bit_depth, uint32_t ms) {
  return static_cast<uint32_t>(static_cast<uint64_t>(sample_rate) * channels * ((bit_depth + 7) / 8) * ms / 1000);
}

/// Bytes of a buffer_size that sendspin-cpp advertises to the server: two thirds, the rest covers what each
/// chunk costs beyond its audio. Its other cap, the largest ring item (about 621 KB by default), is above
/// what 500 ms of any 16 or 24-bit format needs.
inline constexpr uint32_t advertised_buffer_bytes(uint32_t buffer_size) {
  return static_cast<uint32_t>(static_cast<uint64_t>(buffer_size) * 2 / 3);
}

/// The smallest buffer_size whose advertised share holds `needed` bytes.
inline constexpr uint32_t buffer_size_for(uint32_t needed) {
  return static_cast<uint32_t>((static_cast<uint64_t>(needed) * 3 + 1) / 2);
}

}  // namespace esphome::sendspin_
