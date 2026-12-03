#include <gtest/gtest.h>

#include <cstdlib>
#include <random>
#include <utility>
#include <vector>

#include "esphome/components/it8951/it8951_defs.h"
#include "esphome/components/it8951/it8951_pixels.h"

namespace esphome::it8951::testing {
namespace {

constexpr uint16_t PANEL_W = 48;
constexpr uint16_t PANEL_H = 32;

// Native position of one display pixel: swap, then mirror, as IT8951Display::apply_transform_() does
void transform_pixel(uint8_t transform, int &x, int &y) {
  if (transform & TRANSFORM_SWAP_XY)
    std::swap(x, y);
  if (transform & TRANSFORM_MIRROR_X)
    x = PANEL_W - x - 1;
  if (transform & TRANSFORM_MIRROR_Y)
    y = PANEL_H - y - 1;
}

/// An 8-bit grey goes to the nearest of the 16 panel levels, which sit at multiples of 17, and a 5/6/5 grey to the
/// same level as its 8-bit value or a neighbour.
TEST(IT8951Pixels, GreyGoesToTheNearestPanelLevel) {
  for (int value = 0; value < 256; value++) {
    const int nearest = (value + 8) / 17;
    EXPECT_EQ(quantize_8bit_to_nibble(static_cast<uint8_t>(value)), nearest) << value;
    const auto r5 = static_cast<uint16_t>(value >> 3), g6 = static_cast<uint16_t>(value >> 2);
    const int level = rgb565_to_nibble(static_cast<uint16_t>((r5 << 11) | (g6 << 5) | r5));
    EXPECT_LE(std::abs(level - nearest), 1) << value;
  }
  EXPECT_EQ(rgb565_to_nibble(0x0000), 0);
  EXPECT_EQ(rgb565_to_nibble(0xFFFF), 15);
}

/// For each native pixel of the clipped rectangle, the planned walk reads the source pixel that the per-pixel
/// transform sends there: all eight transforms, source padding, and blocks overhanging any edge.
TEST(IT8951FlushPlan, WalkMatchesThePerPixelTransform) {
  std::mt19937 rng(8951);  // NOLINT(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed) reproducible
  for (uint8_t transform = 0; transform < 8; transform++) {
    const bool swap = (transform & TRANSFORM_SWAP_XY) != 0;
    const int display_w = swap ? PANEL_H : PANEL_W;
    const int display_h = swap ? PANEL_W : PANEL_H;
    for (int trial = 0; trial < 300; trial++) {
      const int w = 1 + static_cast<int>(rng() % (display_w + 8));
      const int h = 1 + static_cast<int>(rng() % (display_h + 8));
      const int x_start = static_cast<int>(rng() % (display_w + 16)) - 8;
      const int y_start = static_cast<int>(rng() % (display_h + 16)) - 8;
      const int x_offset = static_cast<int>(rng() % 4);
      const int y_offset = static_cast<int>(rng() % 4);
      const int x_pad = static_cast<int>(rng() % 4);
      const int stride = x_offset + w + x_pad;

      std::vector<int32_t> expected(PANEL_W * PANEL_H, -1);
      int inside = 0;
      for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
          int x = x_start + i;
          int y = y_start + j;
          transform_pixel(transform, x, y);
          if (x < 0 || y < 0 || x >= PANEL_W || y >= PANEL_H)
            continue;
          expected[y * PANEL_W + x] = (y_offset + j) * stride + x_offset + i;
          inside++;
        }
      }

      FlushPlan plan{};
      const bool planned =
          plan_flush(x_start, y_start, w, h, x_offset, y_offset, x_pad, transform, PANEL_W, PANEL_H, plan);
      ASSERT_EQ(planned, inside > 0) << "transform " << +transform << " trial " << trial;
      if (!planned)
        continue;
      ASSERT_EQ(plan.w * plan.h, inside) << "transform " << +transform << " trial " << trial;
      for (int r = 0; r < plan.h; r++) {
        for (int c = 0; c < plan.w; c++) {
          ASSERT_EQ(plan.origin + r * plan.row_step + c * plan.column_step,
                    expected[(plan.y + r) * PANEL_W + plan.x + c])
              << "transform " << +transform << " trial " << trial << " at " << c << "," << r;
        }
      }
    }
  }
}

/// A grayscale row holds each pixel's level, the even pixel of a byte in the high nibble, inverted when asked.
TEST(IT8951PackRow, GrayscaleLevelsInLoadOrder) {
  const uint16_t pixels[4] = {0x0000, 0xFFFF, 0x8410, 0xF800};  // black, white, mid grey, red
  uint8_t src[8];
  for (int i = 0; i < 4; i++) {
    src[i * 2] = pixels[i] >> 8;
    src[i * 2 + 1] = pixels[i] & 0xFF;
  }
  uint8_t out[2];
  pack_row<display::COLOR_BITNESS_565>(out, src, true, 0, 1, 0, 0, 4, PixelFormat{true, false, false});
  EXPECT_EQ(out[0], (0x0 << 4) | 0xF);
  EXPECT_EQ(out[1], (rgb565_to_nibble(0x8410) << 4) | rgb565_to_nibble(0xF800));

  pack_row<display::COLOR_BITNESS_565>(out, src, true, 0, 1, 0, 0, 4, PixelFormat{true, true, false});
  EXPECT_EQ(out[0], (0xF << 4) | 0x0);
}

/// A step of -1 reads the source backwards, as a mirrored block does.
TEST(IT8951PackRow, NegativeStepReadsBackwards) {
  const uint8_t src[4] = {0x00, 0xFF, 0x00, 0xFF};  // 332: black, white, black, white
  uint8_t out[2];
  pack_row<display::COLOR_BITNESS_332>(out, src, false, 3, -1, 0, 0, 4, PixelFormat{true, false, false});
  EXPECT_EQ(out[0], 0xF0);
  EXPECT_EQ(out[1], 0xF0);
}

/// Monochrome rows come in groups of 16 pixels, the byte with pixels 8 to 15 first, a set bit black.
TEST(IT8951PackRow, MonochromeBitLayout) {
  uint8_t src[16 * 3];
  for (int i = 0; i < 16; i++) {
    const uint8_t level = (i == 0 || i == 8 || i == 15) ? 0x00 : 0xFF;
    src[i * 3] = src[i * 3 + 1] = src[i * 3 + 2] = level;
  }
  uint8_t out[2];
  pack_row<display::COLOR_BITNESS_888>(out, src, false, 0, 1, 0, 0, 16, PixelFormat{false, false, false});
  EXPECT_EQ(out[1], 0x01);  // pixel 0
  EXPECT_EQ(out[0], 0x81);  // pixels 8 and 15
}

/// The dither pattern follows the panel position, so two blocks side by side pack the same bits as one block.
TEST(IT8951PackRow, DitherIsContinuousAcrossBlocks) {
  uint8_t src[32];
  for (auto &px : src)
    px = 0x92;  // a mid grey in 332
  const PixelFormat format{false, false, true};
  uint8_t whole[4];
  pack_row<display::COLOR_BITNESS_332>(whole, src, false, 0, 1, 16, 5, 32, format);
  uint8_t left[2];
  uint8_t right[2];
  pack_row<display::COLOR_BITNESS_332>(left, src, false, 0, 1, 16, 5, 16, format);
  pack_row<display::COLOR_BITNESS_332>(right, src, false, 16, 1, 32, 5, 16, format);
  EXPECT_EQ(whole[0], left[0]);
  EXPECT_EQ(whole[1], left[1]);
  EXPECT_EQ(whole[2], right[0]);
  EXPECT_EQ(whole[3], right[1]);
  EXPECT_NE(whole[0] | whole[1], 0) << "a mid grey should dither to some black";
}

/// A fill byte covers a whole byte of pixels in each format.
TEST(IT8951PixelFormat, FillBytes) {
  EXPECT_EQ(fill_byte(Color::WHITE, PixelFormat{true, false, false}), 0xFF);
  EXPECT_EQ(fill_byte(Color::WHITE, PixelFormat{true, true, false}), 0x00);
  EXPECT_EQ(fill_byte(Color::BLACK, PixelFormat{false, false, false}), 0xFF);
  EXPECT_EQ(fill_byte(Color::WHITE, PixelFormat{false, false, false}), 0x00);
  EXPECT_EQ(row_bytes(1872, true), 936);
  EXPECT_EQ(row_bytes(1872, false), 234);
  EXPECT_EQ(row_bytes(20, false), 4);
}

}  // namespace
}  // namespace esphome::it8951::testing
