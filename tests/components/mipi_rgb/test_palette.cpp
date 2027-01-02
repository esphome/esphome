#ifdef USE_HOST
#include <gtest/gtest.h>
#include <cstdlib>
#include "esphome/components/mipi_rgb/fixed_palette.h"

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
  // Blue level 3 is halfway between the first two blue levels (0 and 6).
  constexpr uint16_t key = 3;
  for (unsigned y = 0; y < 4; y++) {
    for (unsigned x = 0; x < 4; x++) {
      const auto expected = (x + y) % 2 == 0 ? 1 : 0;
      EXPECT_EQ(fixed::index<true>(key, x, y), expected);
      EXPECT_EQ(fixed::index<true>(key, x + 476, y + 476), expected);
      EXPECT_EQ(fixed::index<false>(key, x, y), 1);
    }
  }
}

}  // namespace esphome::mipi_rgb::testing

#endif  // USE_HOST
