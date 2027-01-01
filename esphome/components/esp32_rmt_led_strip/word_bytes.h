#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/core/word_access.h"

namespace esphome::esp32_rmt_led_strip {

static constexpr size_t RMT_SYMBOLS_PER_BYTE = 8;

/// Encode as many whole bytes of the frame from byte `index` as `symbols_free` holds, 8 symbols per byte, most
/// significant bit first. `data` is whole aligned words, maybe in 32-bit-only IRAM: each byte (little endian) is
/// taken from a whole-word load. Returns the bytes encoded; the caller ensures one fits.
__attribute__((always_inline)) inline size_t encode_bytes(const void *data, size_t size, size_t index,
                                                          size_t symbols_free, uint32_t *symbols, uint32_t bit0,
                                                          uint32_t bit1) {
  // No std::min: unoptimized builds may call it out of line from flash, which the RMT interrupt must not do
  const size_t room = symbols_free / RMT_SYMBOLS_PER_BYTE;
  const size_t count = room < size - index ? room : size - index;
  const auto *words = static_cast<const uint32_t *>(data);
  for (const size_t end = index + count; index != end; index++) {
    // The byte's top bit in bit 31, so each symbol tests a sign
    int32_t bits = static_cast<int32_t>(word_load(words + index / 4) >> (index % 4 * 8) << 24);
    // Two symbols per pass: on Xtensa as many instructions per symbol as all eight unrolled, in 94 bytes less IRAM
    const uint32_t *const byte_end = symbols + RMT_SYMBOLS_PER_BYTE;
    do {
      symbols[0] = bits < 0 ? bit1 : bit0;
      symbols[1] = (bits << 1) < 0 ? bit1 : bit0;
      bits <<= 2;
      symbols += 2;
    } while (symbols != byte_end);
  }
  return count;
}

}  // namespace esphome::esp32_rmt_led_strip
