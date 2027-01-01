#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "esphome/components/display/display.h"
#include "esphome/core/helpers.h"

namespace esphome::it8951 {

using display::ColorBitness;
using display::ColorUtil;

// How pixels are stored in image memory.
struct PixelFormat {
  bool grayscale;  // 4bpp; otherwise 1bpp, loaded with the 8bpp-packed trick
  bool invert;
  bool dithering;  // monochrome only: ordered dither instead of a fixed threshold
};

// Bytes for `pixels` pixels of one row: two pixels per byte in grayscale; in monochrome one bit per pixel, in whole
// 16-pixel groups.
inline uint16_t row_bytes(uint16_t pixels, bool grayscale) {
  return grayscale ? static_cast<uint16_t>((pixels + 1u) / 2u) : static_cast<uint16_t>((pixels + 15u) / 16u * 2u);
}

// A load starts and ends on this pixel boundary: 4 in grayscale, 16 for the 8bpp-packed monochrome load.
inline uint16_t load_alignment(bool grayscale) { return grayscale ? 4 : 16; }

// The panel's 16 levels sit at 0, 17, ..., 255: the multiply and shift is round(value / 17) without a division
inline uint8_t quantize_8bit_to_nibble(uint8_t value) {
  return static_cast<uint8_t>((static_cast<uint32_t>(value) * 241u + 2048u) >> 12);
}

inline uint8_t color_to_nibble(const Color &color) {
  // Grayscale images are emitted as Color(gray, gray, gray, 0xFF). Handle this shape first so endpoint values don't
  // alias COLOR_ON/OFF.
  if (color.w == 0xFF && color.r == color.g && color.g == color.b)
    return quantize_8bit_to_nibble(color.r);
  if (color.raw_32 == 0)
    return 0x00;  // black
  if (color.raw_32 == 0xFFFFFFFF)
    return 0x0F;  // white
  // Rec.601 luma spreads saturated colours across the mid-range; Rec.709 crams them against white and black, where
  // the 16 panel levels are hard to tell apart.
  return quantize_8bit_to_nibble(display::rec601_luma(color));
}

// Rec.601 luma straight from a 5/6/5 pixel: the weights are scaled so full white lands on 15, and the rounding
// matches quantize_8bit_to_nibble.
inline uint8_t rgb565_to_nibble(uint16_t value) {
  const uint32_t r = (value >> 11) & 0x1F;
  const uint32_t g = (value >> 5) & 0x3F;
  const uint32_t b = value & 0x1F;
  const uint32_t luma = 634u * r + 607u * g + 239u * b;  // 0..65304, 256 times the 8-bit luma
  return static_cast<uint8_t>((luma * 241u + (2048u << 8)) >> 20);
}

inline uint8_t gray_nibble(uint8_t nibble, bool invert) {
  return invert ? static_cast<uint8_t>(0x0F - nibble) : nibble;
}

// 4x4 ordered (Bayer) dither threshold over the luma range (0..65535). A pixel darker than its threshold is black,
// so pale colours become sparse dots instead of white; the thresholds average to the usual 50% cut.
inline uint16_t dither_threshold(uint16_t x, uint16_t y) {
  static constexpr uint8_t BAYER4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  return static_cast<uint16_t>(BAYER4[((y & 3) << 2) | (x & 3)] * 4096u + 2048u);
}

// Whether a pixel at panel position (x, y) is black in monochrome. Rec.601 weights summing to 257, so white is 65535.
inline bool mono_black(const Color &color, uint16_t x, uint16_t y, PixelFormat format) {
  auto luma = static_cast<uint16_t>(77u * color.r + 151u * color.g + 29u * color.b);
  if (format.invert)
    luma = static_cast<uint16_t>(65535u - luma);
  return luma < (format.dithering ? dither_threshold(x, y) : 32768u);
}

// The byte of a row filled with one colour.
inline uint8_t fill_byte(const Color &color, PixelFormat format) {
  const uint8_t nibble = gray_nibble(color_to_nibble(color), format.invert);
  if (format.grayscale)
    return static_cast<uint8_t>((nibble << 4) | nibble);
  return nibble <= 0x07 ? 0xFF : 0x00;
}

// Writes pixel `x` of a 4bpp row; the even pixel of each byte is the high nibble.
inline void set_nibble(uint8_t *row, uint16_t x, uint8_t nibble) {
  uint8_t &byte = row[x >> 1];
  byte = (x & 1) ? static_cast<uint8_t>((byte & 0xF0) | nibble) : static_cast<uint8_t>((byte & 0x0F) | (nibble << 4));
}

// Writes pixel `x` of a monochrome row as the 8bpp-packed little-endian load expects it: pixels come in groups of 16,
// the byte with pixels 8..15 goes first, and the bit is the pixel's position in its byte.
inline void set_mono_bit(uint8_t *row, uint16_t x, bool black) {
  const uint8_t sub = x & 0x0F;
  assign_bits(row[(x >> 4) * 2u + (sub < 8 ? 1u : 0u)], static_cast<uint8_t>(1u << (sub & 0x07)), black);
}

// A block drawn with Display::draw_pixels_at(), mapped to native panel coordinates and clipped: where it lands, and
// how to walk the source so that each native row is read in order. Rotation and mirroring are folded into the steps,
// which may be negative.
struct FlushPlan {
  uint16_t x;
  uint16_t y;
  uint16_t w;
  uint16_t h;
  int32_t origin;       // source pixel index of native pixel (x, y)
  int32_t column_step;  // source index change per native column
  int32_t row_step;     // source index change per native row
};

// Plans a block on a panel of the given native size, with the TRANSFORM_* flags applied as for one pixel: swap, then
// mirror. The arguments are those of Display::draw_pixels_at(). False when none of the block is on the panel.
bool plan_flush(int x_start, int y_start, int w, int h, int x_offset, int y_offset, int x_pad, uint8_t transform,
                uint16_t panel_width, uint16_t panel_height, FlushPlan &plan);

// Packs one native row of a planned block into `out`, starting from source pixel `index`. (x, y) is the panel position
// of its first pixel, which keeps the dither pattern continuous across blocks. BITNESS is a template argument so the
// pixel decode folds at compile time; the format is checked once per row, not per pixel.
template<ColorBitness BITNESS>
void pack_row(uint8_t *out, const uint8_t *src, bool big_endian, int32_t index, int32_t column_step, uint16_t x,
              uint16_t y, uint16_t w, PixelFormat format) {
  std::memset(out, 0, row_bytes(w, format.grayscale));
  if (format.grayscale) {
    for (uint16_t c = 0; c < w; c++, index += column_step) {
      const uint32_t value = ColorUtil::read_packed<BITNESS>(src, static_cast<size_t>(index), big_endian);
      uint8_t nibble;
      if constexpr (BITNESS == display::COLOR_BITNESS_565) {
        // LVGL's own format: weigh the channels where they lie instead of expanding to a Color
        nibble = rgb565_to_nibble(static_cast<uint16_t>(value));
      } else {
        nibble = color_to_nibble(ColorUtil::to_color(value, BITNESS));
      }
      set_nibble(out, c, gray_nibble(nibble, format.invert));
    }
    return;
  }
  for (uint16_t c = 0; c < w; c++, index += column_step) {
    const uint32_t value = ColorUtil::read_packed<BITNESS>(src, static_cast<size_t>(index), big_endian);
    if (mono_black(ColorUtil::to_color(value, BITNESS), static_cast<uint16_t>(x + c), y, format))
      set_mono_bit(out, c, true);
  }
}

}  // namespace esphome::it8951
