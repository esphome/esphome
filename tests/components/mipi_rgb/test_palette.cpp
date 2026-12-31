#ifdef USE_HOST
#include <gtest/gtest.h>
#include <cstdlib>
#include "esphome/components/mipi_rgb/lvgl_palette.h"

namespace esphome::mipi_rgb::testing {

TEST(MipiRgbPalette, FixedColoursStaySolid) {
  for (unsigned i = 0; i < 256; i++) {
    const auto key = fixed::colour(i);
    EXPECT_EQ(fixed::index<false>(key, 0, 0), i);
    for (int y = 0; y < 4; y++) {
      for (int x = 0; x < 4; x++) {
        EXPECT_EQ(fixed::index<true>(key, x, y), i);
      }
    }
  }
}

TEST(MipiRgbPalette, NeutralRamp) {
  for (unsigned g = 0; g < 64; g++) {
    const auto key = ((g >> 1) << 11) | (g << 5) | (g >> 1);
    const auto result = fixed::colour(fixed::index<false>(key, 0, 0));
    EXPECT_EQ(result >> 11, g >> 1);
    EXPECT_EQ(result & 31, g >> 1);
    EXPECT_LE(std::abs(int((result >> 5) & 63) - int(g)), 1);
  }
}

TEST(MipiRgbPalette, BayerUsesPanelCoordinates) {
  const uint32_t palette[256] = {0, 8u << 16};
  adaptive::IndexCache<true> cache;
  unsigned bright = 0;
  // The same cached mix must retain its phase at opposite corners of the panel.
  for (int y = 0; y < 4; y++) {
    for (int x = 0; x < 4; x++) {
      const auto pixel = cache.index(palette, 4, x, y);
      EXPECT_EQ(pixel, fixed::index<true>(3, x, y));
      EXPECT_EQ(pixel, cache.index(palette, 4, x + 476, y + 476));
      bright += pixel;
    }
  }
  EXPECT_EQ(bright, 8u);
  EXPECT_EQ(adaptive::match(palette, 6).coverage, 4);
  EXPECT_EQ(adaptive::match(palette, 31).coverage, 0);
}

TEST(MipiRgbPalette, CacheCollisionsAndEndpoints) {
  uint32_t palette[256] = {233u << 16, 0};
  palette[255] = 0xFFFF0000u;
  adaptive::IndexCache<false> solid;
  adaptive::IndexCache<true> dither;
  // RGB565 values 0 and 233 both hash to slot zero.
  for (unsigned key : {0u, 233u, 0u, 65535u}) {
    const auto expected = key == 0 ? 1 : key == 233 ? 0 : 255;
    EXPECT_EQ(solid.index(palette, key, 0, 0), expected);
    EXPECT_EQ(dither.index(palette, key, 1, 3), expected);
  }
}

}  // namespace esphome::mipi_rgb::testing

#endif  // USE_HOST
