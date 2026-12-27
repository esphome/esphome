#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::tsl2561::testing {

struct LuxCase {
  bool cs_package;
  uint16_t ch0;
  uint16_t ch1;
  float lux;
};

class TSL2561LuxTest : public ::testing::TestWithParam<LuxCase> {};

// TAOS059N datasheet, "Calculating Lux": one ratio in each segment of each package
TEST_P(TSL2561LuxTest, MatchesDatasheetFormula) {
  const LuxCase &c = GetParam();
  Fixture f;
  f.chip.set_is_cs_package(c.cs_package);
  EXPECT_NEAR(f.measure(c.ch0, c.ch1), c.lux, 0.001f);
}

INSTANTIATE_TEST_SUITE_P(Segments, TSL2561LuxTest,
                         ::testing::Values(
                             // CS package
                             LuxCase{true, 1000, 250, 22.9853f},  // 31.5 - 59.3 x 0.25^1.4
                             LuxCase{true, 1000, 600, 5.44f},     // 22.9 - 0.0291 x 600
                             LuxCase{true, 1000, 700, 3.10f},     // 15.7 - 0.0180 x 700
                             LuxCase{true, 1000, 1000, 0.78f},    // 3.38 - 0.00260 x 1000
                             LuxCase{true, 1000, 1500, 0.0f},
                             // T, FN and CL packages
                             LuxCase{false, 1000, 250, 21.4976f},  // 30.4 - 62 x 0.25^1.4
                             LuxCase{false, 1000, 550, 5.35f},     // 22.4 - 0.031 x 550
                             LuxCase{false, 1000, 700, 2.09f},     // 12.8 - 0.0153 x 700
                             LuxCase{false, 1000, 1000, 0.34f},    // 1.46 - 0.00112 x 1000
                             LuxCase{false, 1000, 1500, 0.0f}));

class TSL2561CsLimitTest : public ::testing::TestWithParam<uint16_t> {};

// The CS curve is continuous: the segment below each ratio limit meets the one above it
TEST_P(TSL2561CsLimitTest, SegmentsMeet) {
  const uint16_t ch1 = GetParam();
  Fixture f;
  f.chip.set_is_cs_package(true);
  EXPECT_NEAR(f.measure(10000, ch1 - 1), f.measure(10000, ch1), 0.2f);
}

INSTANTIATE_TEST_SUITE_P(Limits, TSL2561CsLimitTest, ::testing::Values(6500, 8000));

}  // namespace esphome::tsl2561::testing
