#pragma once

#include <cstddef>
#include <cstdint>

#include "colorconv.h"
#include "esphome/components/split_buffer/split_buffer.h"

/* Helpers shared by the four-level grayscale drivers.
 *
 * The framebuffer packs 2 bits per pixel (4 per byte, most significant pixel first, 0 = black,
 * 3 = white). The controllers take each pixel's level split across two 1-bit RAM planes.
 */

namespace esphome::epaper_spi {

// Combine two source bytes (4 pixels each, 2 bits per pixel, most significant pixel first) into
// one plane byte covering the same 8 pixels (1 bit per pixel), choosing high or low bit
inline uint8_t gray4_plane_byte(uint8_t first, uint8_t second, bool high_bit) {
  uint8_t out = 0;
  for (const uint8_t src : {first, second}) {
    for (uint8_t shift = 6;; shift -= 2) {
      const uint8_t level = (src >> shift) & 0x03;
      out = (uint8_t) ((out << 1) | (high_bit ? (level >> 1) : (level & 1)));
      if (shift == 0)
        break;
    }
  }
  return out;
}

/// A framebuffer byte with all four pixels set to the gray level of color.
constexpr uint8_t gray4_fill_byte(Color color) {
  const uint8_t level = color_to_gray4(color);
  return (uint8_t) (level | (level << 2) | (level << 4) | (level << 6));
}

/// Set one pixel, at coordinates that are already rotated, to the gray level of color.
inline void gray4_draw_pixel(split_buffer::SplitBuffer &buffer, size_t row_width, int x, int y, Color color) {
  const uint8_t level = color_to_gray4(color);
  const size_t byte_position = (size_t) y * row_width + x / 4;
  const uint8_t shift = (uint8_t) (6 - 2 * (x % 4));  // most significant pixel first
  const uint8_t original = buffer[byte_position];
  buffer[byte_position] = (uint8_t) ((original & ~(0x03 << shift)) | (level << shift));
}

}  // namespace esphome::epaper_spi
