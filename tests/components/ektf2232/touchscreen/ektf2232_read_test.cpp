#include <gtest/gtest.h>

#include "../common.h"
#include "esphome/core/application.h"

namespace esphome::ektf2232::testing {
namespace {

class EKTF2232ReadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->touch_.set_i2c_bus(&this->bus_);
    this->touch_.set_i2c_address(ADDRESS);
  }

  // A touch loop defers work on the touchscreen; a fresh App drops it before the touchscreen goes away
  void TearDown() override {
    App.~Application();
    new (&App) Application();
  }

  // Without an interrupt pin update() marks the screen as touched and loop() reads the report.
  void poll_() {
    this->touch_.update();
    this->touch_.loop();
  }

  FakeBus bus_;
  EKTF2232Touchscreen touch_;
};

}  // namespace

TEST_F(EKTF2232ReadTest, TouchIsReported) {
  this->poll_();
  auto touches = this->touch_.get_touches();
  ASSERT_EQ(touches.size(), 1u);
  EXPECT_EQ(touches[0].x_raw, 0x134);
  EXPECT_EQ(touches[0].y_raw, 0x256);
  EXPECT_FALSE(this->touch_.status_has_warning());
}

// A failed read must not turn whatever was left in the buffer into touches.
TEST_F(EKTF2232ReadTest, FailedReadReportsNoTouches) {
  this->bus_.fail = true;
  this->poll_();
  EXPECT_TRUE(this->touch_.get_touches().empty());
  EXPECT_TRUE(this->touch_.status_has_warning());
}

TEST_F(EKTF2232ReadTest, WarningClearsOnceReadsWorkAgain) {
  this->bus_.fail = true;
  this->poll_();
  EXPECT_TRUE(this->touch_.status_has_warning());
  this->bus_.fail = false;
  this->poll_();
  EXPECT_EQ(this->touch_.get_touches().size(), 1u);
  EXPECT_FALSE(this->touch_.status_has_warning());
}

}  // namespace esphome::ektf2232::testing
