#include <gtest/gtest.h>

#include "esphome/components/tca9548a/tca9548a.h"

namespace esphome::tca9548a::testing {

static constexpr uint8_t MUX_ADDRESS = 0x70;
static constexpr uint8_t DEVICE_ADDRESS = 0x5A;

// Upstream bus whose next deselect can be made to fail
class FlakyBus final : public i2c::I2CBus {
 public:
  int deselect_failures{0};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    const bool deselect = address == MUX_ADDRESS && write_count == 1 && write_buffer[0] == 0;
    if (deselect && this->deselect_failures > 0) {
      this->deselect_failures--;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    return i2c::ERROR_OK;
  }
  i2c::ErrorCode switch_frequency(uint32_t frequency) override {
    this->frequency = frequency;
    return i2c::ERROR_OK;
  }
  uint32_t get_frequency() const override { return this->frequency; }
  uint32_t frequency{100000};
};

class TCA9548AStatusTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->mux_.set_i2c_bus(&this->bus_);
    this->mux_.set_i2c_address(MUX_ADDRESS);
    this->channel_.set_parent(&this->mux_);
    this->channel_.set_channel(3);
    this->device_.set_i2c_bus(&this->channel_);
    this->device_.set_i2c_address(DEVICE_ADDRESS);
  }

  FlakyBus bus_;
  TCA9548AComponent mux_;
  TCA9548AChannel channel_;
  i2c::I2CDevice device_;
};

TEST_F(TCA9548AStatusTest, FailedDeselectClearsOnTheNextGoodTransfer) {
  const uint8_t value = 7;
  this->bus_.deselect_failures = 1;
  EXPECT_EQ(this->device_.write(&value, 1), i2c::ERROR_OK);
  EXPECT_TRUE(this->mux_.status_has_error());

  EXPECT_EQ(this->device_.write(&value, 1), i2c::ERROR_OK);
  EXPECT_FALSE(this->mux_.status_has_error());
}

TEST_F(TCA9548AStatusTest, FailedDeselectAtAPortFrequencyClearsOnTheNextGoodTransfer) {
  this->channel_.set_frequency(400000);
  const uint8_t value = 7;
  this->bus_.deselect_failures = 1;
  EXPECT_EQ(this->device_.write(&value, 1), i2c::ERROR_OK);
  EXPECT_TRUE(this->mux_.status_has_error());

  EXPECT_EQ(this->device_.write(&value, 1), i2c::ERROR_OK);
  EXPECT_FALSE(this->mux_.status_has_error());
}

}  // namespace esphome::tca9548a::testing
