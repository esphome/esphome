#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::ft5x06::testing {

static constexpr uint8_t EVENT_PUT_DOWN = 0b00;
static constexpr uint8_t EVENT_CONTACT = 0b10;

class FT5x06TouchIdTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->touch_.set_i2c_bus(&this->bus_);
    this->touch_.set_i2c_address(ADDRESS);
  }

  RegisterBus bus_;
  FT5x06Touchscreen touch_;
};

// D-FT5x06-1005 2.1.6: TOUCHn_YH holds the touch ID in bits 7:4 and Y[11:8] in bits 3:0
TEST_F(FT5x06TouchIdTest, ReadsTheTouchIdFromTheHighNibble) {
  this->bus_.registers[FT5X06_TD_STATUS] = 2;
  this->bus_.set_touch(0, EVENT_PUT_DOWN, 0, 100, 200);
  this->bus_.set_touch(1, EVENT_CONTACT, 1, 300, 400);
  this->touch_.update_touches();

  auto touches = this->touch_.get_touches();
  ASSERT_EQ(touches.size(), 2u);
  EXPECT_EQ(touches[0].id, 0);
  EXPECT_EQ(touches[0].x_raw, 100);
  EXPECT_EQ(touches[0].y_raw, 200);
  EXPECT_EQ(touches[1].id, 1);
  EXPECT_EQ(touches[1].x_raw, 300);
  EXPECT_EQ(touches[1].y_raw, 400);
}

// Y[11] shares the register with the ID, so it must not change the ID
TEST_F(FT5x06TouchIdTest, HighYPositionKeepsTheTouchId) {
  this->bus_.registers[FT5X06_TD_STATUS] = 1;
  this->bus_.set_touch(0, EVENT_CONTACT, 2, 100, 0x900);
  this->touch_.update_touches();

  auto touches = this->touch_.get_touches();
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_EQ(touches[0].id, 2);
  EXPECT_EQ(touches[0].y_raw, 0x900);
}

}  // namespace esphome::ft5x06::testing
