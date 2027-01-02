#include <gtest/gtest.h>

#include "esphome/components/mmc5983/mmc5983.h"
#include "esphome/components/sensor/sensor.h"
#include "../polarity_bus.h"

namespace esphome::mmc5983::testing {

namespace {

class MMC5983PolarityTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_i2c_bus(&this->bus_);
    this->sut_.set_i2c_address(ADDRESS);
    this->sut_.set_field_strength_x_sensor(&this->x_);
    this->sut_.set_field_strength_y_sensor(&this->y_);
    this->sut_.set_field_strength_z_sensor(&this->z_);
    // 163.84 counts per uT
    this->bus_.field = {16384, -32768, 49153};
  }

  PolarityBus bus_;
  MMC5983Component sut_;
  sensor::Sensor x_;
  sensor::Sensor y_;
  sensor::Sensor z_;
};

TEST_F(MMC5983PolarityTest, ReportsTheFieldWithThePolarityOfASet) {
  this->sut_.update();
  EXPECT_TRUE(this->bus_.set_polarity);
  ASSERT_TRUE(this->x_.has_state());
  EXPECT_FLOAT_EQ(this->x_.state, 100.0f);
  EXPECT_FLOAT_EQ(this->y_.state, -200.0f);
  EXPECT_FLOAT_EQ(this->z_.state, 49153 / 163.84f);
}

TEST_F(MMC5983PolarityTest, AChipLeftInTheResetStateIsSetBeforeTheRead) {
  this->bus_.set_polarity = false;
  this->sut_.update();
  EXPECT_TRUE(this->bus_.set_polarity);
  ASSERT_TRUE(this->x_.has_state());
  EXPECT_FLOAT_EQ(this->x_.state, 100.0f);
  EXPECT_FLOAT_EQ(this->y_.state, -200.0f);
  EXPECT_FLOAT_EQ(this->z_.state, 49153 / 163.84f);
}

}  // namespace

}  // namespace esphome::mmc5983::testing
