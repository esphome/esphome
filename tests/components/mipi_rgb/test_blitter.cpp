#include <gtest/gtest.h>
#include <tuple>
#include <vector>
#include "esphome/components/mipi_rgb/mipi_rgb_blitter.h"

namespace esphome::mipi_rgb::testing {

static void test_rotation(display::DisplayRotation rotation, int w, int h) {
  constexpr int fb_width = 120;
  constexpr int fb_height = 100;
  constexpr int x_offset = 2, y_offset = 3, x_pad = 4;
  const size_t stride = x_offset + w + x_pad;
  const size_t lines = y_offset + h;

  std::vector<uint16_t> source(stride * lines);
  uint16_t val = 0x1000;
  for (size_t y = 0; y < lines; y++) {
    for (size_t x = 0; x < stride; x++) {
      source[y * stride + x] = val++;
    }
  }

  int x_start = 10;
  int y_start = 8;

  // Run blit_rotated_565
  std::vector<uint16_t> fb_actual(fb_width * fb_height, 0);
  const uint16_t *src_origin = source.data() + (y_offset * stride + x_offset);
  blit_rotated_565(fb_actual.data(), fb_width, fb_height, rotation, src_origin, x_start, y_start, w, h, stride);

  // Compute reference per-pixel using rotate_point
  std::vector<uint16_t> fb_expected(fb_width * fb_height, 0);
  for (int py = 0; py < h; py++) {
    for (int px = 0; px < w; px++) {
      int rx = x_start + px;
      int ry = y_start + py;
      rotate_point(rx, ry, fb_width, fb_height, rotation);
      fb_expected[ry * fb_width + rx] = src_origin[py * stride + px];
    }
  }

  EXPECT_EQ(fb_actual, fb_expected);
}

class MipiRgbBlitter : public ::testing::TestWithParam<std::tuple<display::DisplayRotation, int, int>> {};

TEST_P(MipiRgbBlitter, MatchesRotatePoint) {
  test_rotation(std::get<0>(GetParam()), std::get<1>(GetParam()), std::get<2>(GetParam()));
}

// 7x5 is smaller than one tile; 70x45 spans several tiles with partial tiles at the edges.
INSTANTIATE_TEST_SUITE_P(
    Sizes, MipiRgbBlitter,
    ::testing::Combine(::testing::Values(display::DISPLAY_ROTATION_0_DEGREES, display::DISPLAY_ROTATION_90_DEGREES,
                                         display::DISPLAY_ROTATION_180_DEGREES, display::DISPLAY_ROTATION_270_DEGREES),
                       ::testing::Values(7, 70), ::testing::Values(5, 45)));

}  // namespace esphome::mipi_rgb::testing
