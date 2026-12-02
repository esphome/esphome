#include <gtest/gtest.h>

#include "esphome/components/gt911/touchscreen/gt911_touchscreen.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "../common.h"

namespace esphome::gt911::testing {

static const std::vector<uint8_t> VALID_CONFIG = {0x4F, 0x40, 0x01, 0xF0, 0x00};
static const std::vector<uint8_t> EMPTY_CONFIG = {0x00, 0x00, 0x00, 0x00, 0x00};

class GT911TouchscreenTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->hub_.set_i2c_bus(&this->bus_);
    this->hub_.set_i2c_address(0x5D);
  }

  void TearDown() override {
    App.~Application();
    new (&App) Application();
  }

  // Runs the scheduler for ms milliseconds of real time, as the main loop would
  static void run_scheduler_(uint32_t ms) {
    const uint32_t start = millis();
    while (millis() - start < ms) {
      App.scheduler.call(millis());
      delay(5);
    }
  }

  RegisterBus bus_;
  FakePin reset_;
  GT911Touchscreen hub_;
};

TEST_F(GT911TouchscreenTest, SetupCompletes) {
  this->bus_.registers[0x8047] = VALID_CONFIG;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.can_proceed());
  EXPECT_FALSE(this->hub_.is_failed());
}

TEST_F(GT911TouchscreenTest, SetupFallsBackToTheSecondaryAddress) {
  this->bus_.registers[0x8047] = VALID_CONFIG;
  this->bus_.only_address = 0x14;
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.can_proceed());
  EXPECT_EQ(this->hub_.get_i2c_address(), 0x14);
}

class GT911SetupRetryTest : public GT911TouchscreenTest, public ::testing::WithParamInterface<bool> {
 protected:
  void SetUp() override {
    GT911TouchscreenTest::SetUp();
    if (this->GetParam())
      this->hub_.set_reset_pin(&this->reset_);
  }
};

INSTANTIATE_TEST_SUITE_P(ResetPin, GT911SetupRetryTest, ::testing::Bool());

TEST_P(GT911SetupRetryTest, FailsWithoutTheChip) {
  this->bus_.fail = true;
  this->hub_.setup();
  run_scheduler_(1500);
  EXPECT_FALSE(this->hub_.can_proceed());
  EXPECT_TRUE(this->hub_.is_failed());
}

TEST_P(GT911SetupRetryTest, FailsWithAnEmptyConfiguration) {
  this->bus_.registers[0x8047] = EMPTY_CONFIG;
  this->hub_.setup();
  run_scheduler_(1500);
  EXPECT_FALSE(this->hub_.can_proceed());
  EXPECT_TRUE(this->hub_.is_failed());
}

TEST_P(GT911SetupRetryTest, CompletesOnceTheConfigurationIsLoaded) {
  this->bus_.registers[0x8047] = EMPTY_CONFIG;
  this->hub_.setup();
  run_scheduler_(100);
  EXPECT_FALSE(this->hub_.can_proceed());
  this->bus_.registers[0x8047] = VALID_CONFIG;
  run_scheduler_(1000);
  EXPECT_TRUE(this->hub_.can_proceed());
  EXPECT_FALSE(this->hub_.is_failed());
  if (this->GetParam())
    EXPECT_TRUE(this->reset_.level);
}

}  // namespace esphome::gt911::testing
