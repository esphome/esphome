#include <gtest/gtest.h>

#include <array>

#include "esphome/components/mpr121/mpr121.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::mpr121::testing {

/// Register file with the chip's auto-increment
class RegisterBus final : public i2c::I2CBus {
 public:
  std::array<uint8_t, 256> registers{};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    uint8_t reg = size != 0 ? data[0] : 0;
    for (size_t i = 1; i < size; i++)
      this->registers[reg++] = data[i];
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[reg++];
    return i2c::ERROR_OK;
  }
};

class MPR121DebounceTest : public ::testing::Test {
 protected:
  RegisterBus bus_;
  MPR121Component chip_;

  void SetUp() override { this->chip_.set_i2c_bus(&this->bus_); }

  // setup() configures the chip 100 ms after the soft reset; run the scheduler past it.
  void run_setup_() {
    this->bus_.registers[MPR121_DEBOUNCE] = 0xFF;
    this->chip_.setup();
    delay(150);  // NOLINT
    App.scheduler.call(millis());
    ASSERT_FALSE(this->chip_.is_failed());
  }
};

// MPR121 datasheet (Rev. 4), section 5.7: DR is bits 6:4 and DT is bits 2:0 of register 0x5B
TEST_F(MPR121DebounceTest, WritesTouchToDtAndReleaseToDr) {
  this->chip_.set_touch_debounce(2);
  this->chip_.set_release_debounce(5);
  this->run_setup_();
  EXPECT_EQ(this->bus_.registers[MPR121_DEBOUNCE], 0x52);
}

TEST_F(MPR121DebounceTest, WritesTheMaximumOfEach) {
  this->chip_.set_touch_debounce(7);
  this->chip_.set_release_debounce(7);
  this->run_setup_();
  EXPECT_EQ(this->bus_.registers[MPR121_DEBOUNCE], 0x77);
}

TEST_F(MPR121DebounceTest, DefaultsToNoDebounce) {
  this->chip_.set_touch_debounce(0);
  this->chip_.set_release_debounce(0);
  this->run_setup_();
  EXPECT_EQ(this->bus_.registers[MPR121_DEBOUNCE], 0x00);
}

}  // namespace esphome::mpr121::testing
