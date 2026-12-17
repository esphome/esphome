#pragma once

#include "esphome/components/display/display.h"
#include "esphome/core/helpers.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace esphome::mipi_rgb {

inline void rotate_point(int &x, int &y, int width, int height, display::DisplayRotation rotation) {
  switch (rotation) {
    case display::DISPLAY_ROTATION_0_DEGREES:
      break;
    case display::DISPLAY_ROTATION_90_DEGREES:
      std::swap(x, y);
      x = width - x - 1;
      break;
    case display::DISPLAY_ROTATION_180_DEGREES:
      x = width - x - 1;
      y = height - y - 1;
      break;
    case display::DISPLAY_ROTATION_270_DEGREES:
      std::swap(x, y);
      y = height - y - 1;
      break;
  }
}

// A 90 or 270 degree blit reads the source a column at a time. Working in square tiles keeps the
// source rows of one tile in the cache, which matters when the source is in PSRAM.
static constexpr int BLIT_TILE = 32;

// Write source column px to the contiguous pixels at dest_first + px * dest_step. Row py of the source
// starts at src_first + py * src_step.
inline void blit_columns_tiled(uint16_t *dest_first, ptrdiff_t dest_step, const uint16_t *src_first, ptrdiff_t src_step,
                               int w, int h) {
  for (int px0 = 0; px0 < w; px0 += BLIT_TILE) {
    const int px1 = clamp_at_most(px0 + BLIT_TILE, w);
    for (int py0 = 0; py0 < h; py0 += BLIT_TILE) {
      const int py1 = clamp_at_most(py0 + BLIT_TILE, h);
      for (int px = px0; px < px1; px++) {
        uint16_t *dest = dest_first + px * dest_step + py0;
        for (int py = py0; py < py1; py++) {
          *dest++ = src_first[py * src_step + px];
        }
      }
    }
  }
}

inline void blit_rotated_565(uint16_t *fb, int fb_width, int fb_height, display::DisplayRotation rotation,
                             const uint16_t *src_origin, int x_start, int y_start, int w, int h, size_t stride) {
  switch (rotation) {
    case display::DISPLAY_ROTATION_0_DEGREES: {
      for (int py = 0; py < h; py++) {
        memcpy(&fb[(y_start + py) * fb_width + x_start], src_origin + static_cast<size_t>(py) * stride,
               w * sizeof(uint16_t));
      }
      break;
    }
    case display::DISPLAY_ROTATION_90_DEGREES: {
      const size_t x_dest_offset = fb_width - y_start - h;
      const auto row_step = static_cast<ptrdiff_t>(stride);
      blit_columns_tiled(&fb[x_start * fb_width + x_dest_offset], fb_width, src_origin + (h - 1) * row_step, -row_step,
                         w, h);
      break;
    }
    case display::DISPLAY_ROTATION_180_DEGREES: {
      const size_t x_dest_offset = fb_width - x_start - w;
      for (int py = 0; py < h; py++) {
        uint16_t *dest = &fb[(fb_height - 1 - (y_start + py)) * fb_width + x_dest_offset];
        const uint16_t *src_row = src_origin + static_cast<size_t>(py) * stride;
        for (int px = 0; px < w; px++) {
          *dest++ = src_row[w - 1 - px];
        }
      }
      break;
    }
    case display::DISPLAY_ROTATION_270_DEGREES: {
      blit_columns_tiled(&fb[(fb_height - 1 - x_start) * fb_width + y_start], -fb_width, src_origin,
                         static_cast<ptrdiff_t>(stride), w, h);
      break;
    }
  }
}

}  // namespace esphome::mipi_rgb
