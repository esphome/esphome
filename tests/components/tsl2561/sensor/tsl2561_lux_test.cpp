#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::tsl2561::testing {

// TAOS059N datasheet, "Calculating Lux", CS package:
// for 0.65 < CH1/CH0 <= 0.80, Lux = 0.0157 x CH0 - 0.0180 x CH1
TEST(TSL2561LuxTest, CsPackageThirdSegment) {
  Fixture f;
  f.chip.set_is_cs_package(true);
  EXPECT_NEAR(f.measure(1000, 700), 15.7f - 12.6f, 0.001f);
}

// The CS curve is continuous: each segment meets its neighbours at the ratio limits
TEST(TSL2561LuxTest, CsPackageSegmentsMeet) {
  Fixture f;
  f.chip.set_is_cs_package(true);
  // 0.52 < ratio < 0.65 against ratio = 0.65
  EXPECT_NEAR(f.measure(10000, 6499), f.measure(10000, 6500), 0.2f);
  // 0.65 < ratio < 0.80 against ratio = 0.80
  EXPECT_NEAR(f.measure(10000, 7999), f.measure(10000, 8000), 0.2f);
}

// T, FN and CL package: for 0.61 < CH1/CH0 <= 0.80, Lux = 0.0128 x CH0 - 0.0153 x CH1
TEST(TSL2561LuxTest, TPackageThirdSegment) {
  Fixture f;
  EXPECT_NEAR(f.measure(1000, 700), 12.8f - 10.71f, 0.001f);
}

}  // namespace esphome::tsl2561::testing
