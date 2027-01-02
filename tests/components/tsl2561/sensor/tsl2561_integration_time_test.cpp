#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::tsl2561::testing {

// Datasheet, "Calculating Lux": counts at 101 ms are scaled to 402 ms by 322/81 (CHSCALE_TINT1 = 0x0fe7),
// the ratio of the 322 and 81 integration cycles. 101 ms is the nominal integration time for 81 cycles.
TEST(TSL2561IntegrationTimeTest, Scales101msCountsBy322Over81) {
  Fixture f;
  const float lux_402ms = f.measure(10000, 2500);
  f.chip.set_integration_time(TSL2561_INTEGRATION_101MS);
  const float lux_101ms = f.measure(10000, 2500);
  EXPECT_NEAR(lux_101ms / lux_402ms, 322.0f / 81.0f, 0.01f);
}

}  // namespace esphome::tsl2561::testing
