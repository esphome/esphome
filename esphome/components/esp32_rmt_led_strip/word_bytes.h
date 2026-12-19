#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/core/word_access.h"

namespace esphome::esp32_rmt_led_strip {

static constexpr size_t RMT_SYMBOLS_PER_BYTE = 8;

/// Encode as many whole bytes of the frame from byte `index` as `symbols_free` holds, 8 symbols per byte, most
/// significant bit first. `data` is whole aligned words, maybe in 32-bit-only IRAM: each word is loaded once and its
/// bytes (little endian) taken from the register. Returns the bytes encoded; the caller ensures one fits.
template<typename Symbol>
__attribute__((always_inline)) inline size_t encode_bytes(const void *data, size_t size, size_t index,
                                                          size_t symbols_free, Symbol *symbols, const Symbol &bit0,
                                                          const Symbol &bit1) {
  // No std::min: unoptimized builds may call it out of line from flash, which the RMT interrupt must not do
  const size_t room = symbols_free / RMT_SYMBOLS_PER_BYTE;
  const size_t count = room < size - index ? room : size - index;
  const auto *next = static_cast<const uint32_t *>(data) + index / 4;
  // A call can start mid-word
  uint32_t word = word_load(next++) >> (index % 4 * 8);
  size_t left_in_word = 4 - index % 4;
  for (size_t n = count; n != 0; n--) {
    if (left_in_word == 0) {
      word = word_load(next++);
      left_in_word = 4;
    }
    // The byte's top bit in bit 31, so each step tests the sign
    uint32_t bits = word << 24;
    word >>= 8;
    left_in_word--;
    for (size_t i = 0; i < RMT_SYMBOLS_PER_BYTE; i++, bits <<= 1)
      *symbols++ = static_cast<int32_t>(bits) < 0 ? bit1 : bit0;
  }
  return count;
}

}  // namespace esphome::esp32_rmt_led_strip
