#ifdef USE_HOST

#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/tsl2591/tsl2591.h"

namespace esphome::tsl2591::testing {

static constexpr float DEVICE_FACTOR = 53.0f;
static constexpr float GLASS_ATTENUATION_FACTOR = 7.7f;

class TSL2591Test : public ::testing::Test {
 protected:
  TSL2591Component chip_;

  void SetUp() override {
    this->chip_.name_ = "tsl2591";
    this->chip_.set_integration_time(TSL2591_INTEGRATION_TIME_100MS);
    this->chip_.gain_ = TSL2591_GAIN_LOW;
    this->chip_.set_device_and_glass_attenuation_factors(DEVICE_FACTOR, GLASS_ATTENUATION_FACTOR);
  }
};

TEST_F(TSL2591Test, ZeroFullSpectrumWithInfraredIsDark) {
  const float lux = this->chip_.get_calculated_lux(0, 3);
  EXPECT_TRUE(std::isfinite(lux));
  EXPECT_FLOAT_EQ(lux, 0.0f);
}

TEST_F(TSL2591Test, InfraredAboveFullSpectrumIsDark) {
  EXPECT_FLOAT_EQ(this->chip_.get_calculated_lux(2, 5), 0.0f);
  EXPECT_FLOAT_EQ(this->chip_.get_calculated_lux(100, 101), 0.0f);
}

TEST_F(TSL2591Test, EqualChannelsAreDark) { EXPECT_FLOAT_EQ(this->chip_.get_calculated_lux(40, 40), 0.0f); }

TEST_F(TSL2591Test, NormalReadingIsUnchanged) {
  const float cpl = 100.0f / (DEVICE_FACTOR * GLASS_ATTENUATION_FACTOR);
  EXPECT_FLOAT_EQ(this->chip_.get_calculated_lux(1000, 200), 800.0f * 0.8f / cpl);
}

TEST_F(TSL2591Test, BothChannelsZeroIsDark) { EXPECT_FLOAT_EQ(this->chip_.get_calculated_lux(0, 0), 0.0f); }

TEST_F(TSL2591Test, SaturatedChannelIsNan) { EXPECT_TRUE(std::isnan(this->chip_.get_calculated_lux(36863, 100))); }

}  // namespace esphome::tsl2591::testing

#endif
