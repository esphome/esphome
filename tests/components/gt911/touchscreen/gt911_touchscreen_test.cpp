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

  RegisterBus bus_;
  FakePin reset_;
  GT911Touchscreen hub_;
};

TEST_F(GT911TouchscreenTest, SetupCompletes) {
  this->bus_.registers[0x8047] = VALID_CONFIG;
  this->hub_.setup();
  EXPECT_EQ(this->bus_.reads[0x804D], 1u);
  EXPECT_FALSE(this->hub_.is_failed());
}

TEST_F(GT911TouchscreenTest, SetupFallsBackToTheSecondaryAddress) {
  this->bus_.registers[0x8047] = VALID_CONFIG;
  this->bus_.only_address = 0x14;
  this->hub_.setup();
  EXPECT_EQ(this->bus_.reads[0x804D], 1u);
  EXPECT_EQ(this->hub_.get_i2c_address(), 0x14);
}

class GT911SetupRetryTest : public GT911TouchscreenTest, public ::testing::WithParamInterface<bool> {
 protected:
  void SetUp() override {
    GT911TouchscreenTest::SetUp();
    if (GetParam())
      this->hub_.set_reset_pin(&this->reset_);
  }
};

INSTANTIATE_TEST_SUITE_P(ResetPin, GT911SetupRetryTest, ::testing::Bool());

TEST_P(GT911SetupRetryTest, FailsWithoutTheChip) {
  this->bus_.fail = true;
  this->hub_.setup();
  run_until_idle(2500);
  EXPECT_TRUE(this->hub_.is_failed());
  EXPECT_EQ(this->reset_.rising_edges, GetParam() ? 3u : 0u);
}

TEST_P(GT911SetupRetryTest, EmptyConfigurationStillCompletesAfterThreeAttempts) {
  this->bus_.registers[0x8047] = EMPTY_CONFIG;
  this->hub_.setup();
  run_until_idle(2500);
  EXPECT_FALSE(this->hub_.is_failed());
  EXPECT_EQ(this->bus_.reads[0x8047], 3u);
  EXPECT_EQ(this->bus_.reads[0x804D], 1u);
  EXPECT_EQ(this->reset_.rising_edges, GetParam() ? 3u : 0u);
}

TEST_P(GT911SetupRetryTest, CompletesAfterOneRetryOnceTheConfigurationIsLoaded) {
  this->bus_.registers[0x8047] = EMPTY_CONFIG;
  this->hub_.setup();
  run_until([this] { return this->bus_.reads[0x8047] == 1; }, 1500);
  ASSERT_EQ(this->bus_.reads[0x8047], 1u);
  this->bus_.registers[0x8047] = VALID_CONFIG;
  run_until_idle(1500);
  EXPECT_FALSE(this->hub_.is_failed());
  EXPECT_EQ(this->bus_.reads[0x8047], 2u);
  EXPECT_EQ(this->bus_.reads[0x804D], 1u);
  EXPECT_EQ(this->reset_.rising_edges, GetParam() ? 2u : 0u);
}

TEST_F(GT911TouchscreenTest, ResetHoldsInterruptLowAndWaitsBeforeEachConfigurationRead) {
  EventLog log;
  FakePin interrupt;
  this->reset_.name = "reset";
  this->reset_.log = &log;
  interrupt.name = "int";
  interrupt.log = &log;
  this->bus_.log = &log;
  this->hub_.set_reset_pin(&this->reset_);
  this->hub_.set_interrupt_pin(&interrupt);
  this->bus_.registers[0x8047] = EMPTY_CONFIG;
  this->hub_.setup();
  run_until([this] { return this->bus_.reads[0x8047] == 1; }, 1500);
  this->bus_.registers[0x8047] = VALID_CONFIG;
  run_until_idle(1500);
  ASSERT_EQ(this->bus_.reads[0x8047], 2u);

  const auto &events = log.events;
  auto find = [&events](const char *name, size_t from) {
    for (size_t i = from; i < events.size(); i++) {
      if (events[i].first == name)
        return i;
    }
    return events.size();
  };
  size_t from = 0;
  for (int attempt = 0; attempt < 2; attempt++) {
    SCOPED_TRACE(attempt);
    const size_t reset_low = find("reset low", from);
    const size_t int_output = find("int output", reset_low);
    const size_t int_low = find("int low", int_output);
    const size_t reset_high = find("reset high", int_low);
    const size_t int_input = find("int input", int_low);
    const size_t read = find("config read", int_input);
    ASSERT_LT(read, events.size());
    EXPECT_LT(reset_high, int_input);
    EXPECT_GE(events[read].second - events[int_input].second, 50u);
    from = read + 1;
  }
}

}  // namespace esphome::gt911::testing
