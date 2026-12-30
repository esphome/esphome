#include <gtest/gtest.h>

#include "esphome/components/mmc5603/mmc5603.h"
#include "esphome/components/sensor/sensor.h"
#include "../common.h"

namespace esphome::mmc5603::testing {

namespace {

// 20 bit output: Xout0 (00H) = Xout[19:12], Xout1 (01H) = Xout[11:4], Xout2 (06H) bits 7:4 = Xout[3:0],
// bits 3:0 read as 0. Y and Z follow at 02H/03H/07H and 04H/05H/08H. 0.00625 uT per LSB, zero at 2^19.
class MMC5603OutputTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_i2c_bus(&this->bus_);
    this->sut_.set_i2c_address(ADDRESS);
    this->sut_.set_field_strength_x_sensor(&this->x_);
    this->sut_.set_field_strength_y_sensor(&this->y_);
    this->sut_.set_field_strength_z_sensor(&this->z_);
  }

  void set_axis_(uint8_t reg0, uint8_t reg1, uint8_t reg2, uint32_t raw) {
    this->bus_.registers[reg0] = (raw >> 12) & 0xFF;
    this->bus_.registers[reg1] = (raw >> 4) & 0xFF;
    this->bus_.registers[reg2] = (raw & 0x0F) << 4;
  }

  RegisterBus bus_;
  MMC5603Component sut_;
  sensor::Sensor x_;
  sensor::Sensor y_;
  sensor::Sensor z_;
};

TEST_F(MMC5603OutputTest, ZeroField) {
  this->set_axis_(0x00, 0x01, 0x06, 1 << 19);
  this->set_axis_(0x02, 0x03, 0x07, 1 << 19);
  this->set_axis_(0x04, 0x05, 0x08, 1 << 19);
  this->sut_.update();
  EXPECT_FLOAT_EQ(this->x_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->y_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->z_.state, 0.0f);
}

TEST_F(MMC5603OutputTest, LowFourBitsComeFromTheUpperNibble) {
  this->set_axis_(0x00, 0x01, 0x06, (1 << 19) + 15);
  this->set_axis_(0x02, 0x03, 0x07, (1 << 19) - 8);
  this->set_axis_(0x04, 0x05, 0x08, (1 << 19) + 1600 + 3);
  this->sut_.update();
  EXPECT_FLOAT_EQ(this->x_.state, 15 * 0.00625f);
  EXPECT_FLOAT_EQ(this->y_.state, -8 * 0.00625f);
  EXPECT_FLOAT_EQ(this->z_.state, 1603 * 0.00625f);
}

}  // namespace

}  // namespace esphome::mmc5603::testing
