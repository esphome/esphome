#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::dps310::testing {

struct TemperatureCase {
  int16_t c0;
  int16_t c1;
  int32_t raw;
  float celsius;
};

class DPS310TemperatureTest : public ::testing::TestWithParam<TemperatureCase> {};

// DPS310 datasheet v1.2, 4.9.2: Tcomp = c0 * 0.5 + c1 * Traw_sc, with kT = 1572864 for 2x oversampling
TEST_P(DPS310TemperatureTest, MatchesDatasheetFormula) {
  const TemperatureCase &c = GetParam();
  Fixture f;
  EXPECT_FLOAT_EQ(f.measure(c.c0, c.c1, c.raw), c.celsius);
}

INSTANTIATE_TEST_SUITE_P(Coefficients, DPS310TemperatureTest,
                         ::testing::Values(TemperatureCase{204, -261, 466944, 24.515625f},  // even c0
                                           TemperatureCase{205, -261, 466944, 25.015625f},  // 102.5 - 77.484375
                                           TemperatureCase{-3, 0, 0, -1.5f},                // odd negative c0
                                           TemperatureCase{-4, 0, 0, -2.0f}));

}  // namespace esphome::dps310::testing
