#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

#include "esphome/components/display/display_color_utils.h"
#include "esphome/core/color.h"
#include "esphome/core/helpers.h"

namespace esphome::epaper_parallel {

static constexpr uint8_t TRANSFORM_MIRROR_X = 1;
static constexpr uint8_t TRANSFORM_MIRROR_Y = 2;
static constexpr uint8_t TRANSFORM_SWAP_XY = 4;

// Each RGB565 channel's share of the Rec. 601 luma that Gray4Canvas::color_to_level() takes, so a 565 pixel becomes
// a gray level with three table reads and the same result as converting it to a Color first
struct Luma565 {
  uint16_t red[32];
  uint16_t green[64];
  uint16_t blue[32];
};

constexpr Luma565 make_luma565() {
  Luma565 table{};
  for (uint8_t i = 0; i != 32; i++) {
    table.red[i] = display::expand_field(i, 5) * display::REC601_LUMA_R;
    table.blue[i] = display::expand_field(i, 5) * display::REC601_LUMA_B;
  }
  for (uint8_t i = 0; i != 64; i++)
    table.green[i] = display::expand_field(i, 6) * display::REC601_LUMA_G;
  return table;
}

inline constexpr Luma565 LUMA_565 = make_luma565();

/// A 4-bit gray image in the panel's own row order, two pixels per byte with the left pixel in the low nibble,
/// drawn in display coordinates through a transform of swapped and mirrored axes.
class Gray4Canvas {
 public:
  void init(uint8_t *buffer, uint16_t width, uint16_t height) {
    this->buffer_ = buffer;
    this->width_ = width;
    this->height_ = height;
    this->row_bytes_ = width / 2;
  }
  void set_transform(uint8_t transform) { this->transform_ = transform; }
  /// The transform that applies a configured mirror and then a display rotation of 0, 90, 180 or 270 degrees
  static uint8_t rotated(uint8_t transform, int degrees) {
    switch (degrees) {
      case 90:
        return transform ^ (TRANSFORM_SWAP_XY | TRANSFORM_MIRROR_X);
      case 180:
        return transform ^ (TRANSFORM_MIRROR_X | TRANSFORM_MIRROR_Y);
      case 270:
        return transform ^ (TRANSFORM_SWAP_XY | TRANSFORM_MIRROR_Y);
      default:
        return transform;
    }
  }
  uint8_t get_transform() const { return this->transform_; }
  bool axes_swapped() const { return this->transform_ & TRANSFORM_SWAP_XY; }
  int get_width() const { return this->axes_swapped() ? this->height_ : this->width_; }
  int get_height() const { return this->axes_swapped() ? this->width_ : this->height_; }
  size_t size() const { return static_cast<size_t>(this->row_bytes_) * this->height_; }

  /// Gray level 0 (black) to 15 (white): the brighter of the white channel and the RGB luma
  static ESPHOME_ALWAYS_INLINE uint8_t color_to_level(Color color) {
    return display::ColorUtil::color_to_grayscale4(color);
  }

  void fill(uint8_t level) { memset(this->buffer_, level | (level << 4), this->size()); }

  /// Draws one pixel in display coordinates; one outside the image is ignored.
  ESPHOME_ALWAYS_INLINE void draw_pixel(int x, int y, uint8_t level) {
    if (!this->to_panel_(x, y))
      return;
    this->set_level_(x, y, level);
  }

  /// Draws an RGB565 block, which must lie inside the image, with the same result as draw_pixel() for each pixel
  /// of its color. The source stride is x_offset + w + x_pad pixels.
  void draw_rgb565(int x_start, int y_start, int w, int h, const uint8_t *ptr, bool big_endian, int x_offset,
                   int y_offset, int x_pad) {
    if (this->axes_swapped()) {
      if (big_endian) {
        this->draw_rgb565_<true, true>(x_start, y_start, w, h, ptr, x_offset, y_offset, x_pad);
      } else {
        this->draw_rgb565_<true, false>(x_start, y_start, w, h, ptr, x_offset, y_offset, x_pad);
      }
    } else if (big_endian) {
      this->draw_rgb565_<false, true>(x_start, y_start, w, h, ptr, x_offset, y_offset, x_pad);
    } else {
      this->draw_rgb565_<false, false>(x_start, y_start, w, h, ptr, x_offset, y_offset, x_pad);
    }
  }

 protected:
  // Maps display coordinates to the panel's; false when the point is outside the image
  ESPHOME_ALWAYS_INLINE bool to_panel_(int &x, int &y) const {
    if (this->transform_ & TRANSFORM_SWAP_XY)
      std::swap(x, y);
    if (this->transform_ & TRANSFORM_MIRROR_X)
      x = this->width_ - x - 1;
    if (this->transform_ & TRANSFORM_MIRROR_Y)
      y = this->height_ - y - 1;
    return x >= 0 && y >= 0 && x < this->width_ && y < this->height_;
  }

  ESPHOME_ALWAYS_INLINE void set_level_(int x, int y, uint8_t level) {
    set_nibble(this->buffer_[static_cast<size_t>(y) * this->row_bytes_ + x / 2], x & 1, level);
  }

  template<bool BigEndian> static uint8_t level_565(const uint8_t *source) {
    const uint16_t value = BigEndian ? encode_uint16(source[0], source[1]) : encode_uint16(source[1], source[0]);
    // The luma is rounded to 8 bits and then scaled to 4, which is one shift
    return (LUMA_565.red[value >> 11] + LUMA_565.green[(value >> 5) & 0x3F] + LUMA_565.blue[value & 0x1F] + 128) >> 12;
  }

  static ESPHOME_ALWAYS_INLINE void set_nibble(uint8_t &byte, bool high, uint8_t level) {
    byte = high ? (byte & 0x0F) | (level << 4) : (byte & 0xF0) | level;
  }

  // Without SwapAxes a source row runs along a panel row, and two neighboring pixels fill one byte. With it a source
  // row runs down a panel column, and two neighboring source rows fill the two halves of each byte.
  template<bool SwapAxes, bool BigEndian>
  void HOT draw_rgb565_(int x_start, int y_start, int w, int h, const uint8_t *ptr, int x_offset, int y_offset,
                        int x_pad) {
    const size_t stride = static_cast<size_t>(x_offset + w + x_pad) * 2;
    const uint8_t *first_row = ptr + y_offset * stride + x_offset * 2;
    if constexpr (SwapAxes) {
      const ptrdiff_t byte_step =
          (this->transform_ & TRANSFORM_MIRROR_Y ? -1 : 1) * static_cast<ptrdiff_t>(this->row_bytes_);
      for (int j = 0; j < h;) {
        int px = x_start;
        int py = y_start + j;
        this->to_panel_(px, py);
        uint8_t *byte = this->buffer_ + static_cast<size_t>(py) * this->row_bytes_ + px / 2;
        const uint8_t *source = first_row + j * stride;
        int qx = x_start;
        int qy = y_start + j + 1;
        if (j + 1 < h && this->to_panel_(qx, qy) && qx / 2 == px / 2) {
          const uint8_t *low = (px & 1) ? source + stride : source;
          const uint8_t *high = (px & 1) ? source : source + stride;
          for (int i = 0; i != w; i++, low += 2, high += 2, byte += byte_step)
            *byte = level_565<BigEndian>(low) | (level_565<BigEndian>(high) << 4);
          j += 2;
          continue;
        }
        for (int i = 0; i != w; i++, source += 2, byte += byte_step)
          set_nibble(*byte, px & 1, level_565<BigEndian>(source));
        j++;
      }
      return;
    }
    const bool reverse = this->transform_ & TRANSFORM_MIRROR_X;
    for (int j = 0; j != h; j++) {
      int px = x_start;
      int py = y_start + j;
      this->to_panel_(px, py);
      uint8_t *line = this->buffer_ + static_cast<size_t>(py) * this->row_bytes_;
      const uint8_t *source = first_row + j * stride;
      int i = 0;
      if (!reverse) {
        if (px & 1) {
          set_nibble(line[px / 2], true, level_565<BigEndian>(source));
          i++, px++, source += 2;
        }
        for (; i + 1 < w; i += 2, px += 2, source += 4)
          line[px / 2] = level_565<BigEndian>(source) | (level_565<BigEndian>(source + 2) << 4);
      } else {
        if (!(px & 1)) {
          set_nibble(line[px / 2], false, level_565<BigEndian>(source));
          i++, px--, source += 2;
        }
        for (; i + 1 < w; i += 2, px -= 2, source += 4)
          line[px / 2] = (level_565<BigEndian>(source) << 4) | level_565<BigEndian>(source + 2);
      }
      if (i < w)
        set_nibble(line[px / 2], px & 1, level_565<BigEndian>(source));
    }
  }

  uint8_t *buffer_{nullptr};
  uint16_t width_{0};
  uint16_t height_{0};
  uint16_t row_bytes_{0};
  uint8_t transform_{0};
};

}  // namespace esphome::epaper_parallel
