#include <cmath>

#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::tsl2561::testing {

struct SaturationCase {
  TSL2561IntegrationTime integration_time;
  uint16_t ch0;
  uint16_t ch1;
  bool saturated;
};

class TSL2561SaturationTest : public ::testing::TestWithParam<SaturationCase> {};

// Datasheet, "Integration time": full scale is 5047 counts at 13.7 ms, 37177 at 101 ms and 65535 at 402 ms
TEST_P(TSL2561SaturationTest, ReportsNanAtFullScale) {
  const SaturationCase &c = GetParam();
  Fixture f;
  f.chip.set_integration_time(c.integration_time);
  EXPECT_EQ(std::isnan(f.measure(c.ch0, c.ch1)), c.saturated);
}

INSTANTIATE_TEST_SUITE_P(FullScale, TSL2561SaturationTest,
                         ::testing::Values(
                             // 13.7 ms
                             SaturationCase{TSL2561_INTEGRATION_14MS, 5047, 1000, true},
                             SaturationCase{TSL2561_INTEGRATION_14MS, 5047, 5047, true},
                             SaturationCase{TSL2561_INTEGRATION_14MS, 5046, 1000, false},
                             // 101 ms
                             SaturationCase{TSL2561_INTEGRATION_101MS, 37177, 10000, true},
                             SaturationCase{TSL2561_INTEGRATION_101MS, 37176, 10000, false},
                             // 402 ms
                             SaturationCase{TSL2561_INTEGRATION_402MS, 65535, 10000, true},
                             SaturationCase{TSL2561_INTEGRATION_402MS, 65534, 10000, false}));

}  // namespace esphome::tsl2561::testing
