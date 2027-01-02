#include <gtest/gtest.h>

#include "esphome/components/apds9306/apds9306.h"
#include "../common.h"

namespace esphome::apds9306::testing {

namespace {

class APDS9306LuxTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_i2c_bus(&this->bus_);
    this->sut_.set_i2c_address(ADDRESS);
    this->sut_.set_ambient_light_gain(AMBIENT_LIGHT_GAIN_1);
  }

  float measure_(MeasurementBitWidth bit_width, MeasurementRate rate, uint32_t counts) {
    this->sut_.set_bit_width(bit_width);
    this->sut_.set_measurement_rate(rate);
    this->bus_.set_als_counts(counts);
    this->sut_.update();
    return this->sut_.state;
  }

  RegisterBus bus_;
  APDS9306 sut_;
};

// 18 bit resolution integrates for 100 ms, the reference time: counts / gain is the lux value.
TEST_F(APDS9306LuxTest, DefaultSettings) {
  EXPECT_FLOAT_EQ(this->measure_(MEASUREMENT_BIT_WIDTH_18, MEASUREMENT_RATE_100, 2000), 2000.0f);
}

// The integration time comes from the resolution field (bits 6:4 of ALS_MEAS_RATE), not from the
// measurement rate, which only sets how often a conversion starts.
TEST_F(APDS9306LuxTest, ScalesByIntegrationTime) {
  // 16 bit: 25 ms, a quarter of the counts the reference time would give
  EXPECT_FLOAT_EQ(this->measure_(MEASUREMENT_BIT_WIDTH_16, MEASUREMENT_RATE_100, 500), 2000.0f);
  // 20 bit: 400 ms, four times the counts
  EXPECT_FLOAT_EQ(this->measure_(MEASUREMENT_BIT_WIDTH_20, MEASUREMENT_RATE_500, 8000), 2000.0f);
  // 13 bit: 3.125 ms, 1/32 of the counts
  EXPECT_FLOAT_EQ(this->measure_(MEASUREMENT_BIT_WIDTH_13, MEASUREMENT_RATE_25, 100), 3200.0f);
}

TEST_F(APDS9306LuxTest, MeasurementRateDoesNotScale) {
  EXPECT_FLOAT_EQ(this->measure_(MEASUREMENT_BIT_WIDTH_18, MEASUREMENT_RATE_2000, 2000), 2000.0f);
  EXPECT_FLOAT_EQ(this->measure_(MEASUREMENT_BIT_WIDTH_18, MEASUREMENT_RATE_25, 2000), 2000.0f);
}

}  // namespace

}  // namespace esphome::apds9306::testing
