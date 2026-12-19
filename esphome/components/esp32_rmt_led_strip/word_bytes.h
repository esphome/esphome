#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/core/word_access.h"

namespace esphome::esp32_rmt_led_strip {

/// Byte `index` of a word-only buffer, read through a whole-word load (little endian).
__attribute__((always_inline)) inline uint8_t word_byte_at(const void *buf, size_t index) {
  return word_load(static_cast<const uint32_t *>(buf) + index / 4) >> ((index % 4) * 8);
}

}  // namespace esphome::esp32_rmt_led_strip
