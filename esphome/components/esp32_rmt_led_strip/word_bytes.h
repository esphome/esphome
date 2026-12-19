#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/core/word_access.h"

namespace esphome::esp32_rmt_led_strip {

/// Copy bytes into a word-only buffer a word at a time; the last word is zero padded.
void word_copy_in_bytes(uint32_t *dst, const uint8_t *src, size_t bytes);

/// Byte `index` of a word-only buffer, read through a whole-word load (little endian).
__attribute__((always_inline)) inline uint8_t word_byte_at(const void *buf, size_t index) {
  return word_load(static_cast<const uint32_t *>(buf) + index / 4) >> ((index % 4) * 8);
}

}  // namespace esphome::esp32_rmt_led_strip
