#include <gtest/gtest.h>

#include "esphome/components/as3935_i2c/as3935_i2c.h"

namespace esphome::as3935_i2c::testing {

static constexpr uint8_t REG_THRESHOLD = 0x01;  // NF_LEV [6:4], WDTH [3:0]
static constexpr uint8_t REG_LIGHTNING = 0x02;  // SREJ [3:0]

// Models the AS3935 register map: one byte per register, addressed by the first byte written.
class ThresholdBus : public i2c::I2CBus {
 public:
  static constexpr uint8_t ADDRESS = 0x03;

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(address, ADDRESS);
    if (write_count == 0)
      return i2c::ERROR_OK;
    uint8_t reg = write_buffer[0];
    for (size_t i = 1; i < write_count; i++, reg++)
      this->regs[reg] = write_buffer[i];
    for (size_t i = 0; i < read_count; i++, reg++)
      read_buffer[i] = this->regs[reg];
    return i2c::ERROR_OK;
  }

  uint8_t regs[0x40]{};
};

class AS3935ThresholdTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(ThresholdBus::ADDRESS);
    // Chip defaults: NF_LEV, WDTH and SREJ are all 2
    this->bus_.regs[REG_THRESHOLD] = 0x22;
    this->bus_.regs[REG_LIGHTNING] = 0xC2;
  }

  ThresholdBus bus_;
  I2CAS3935Component component_;
};

// AS3935 datasheet v1-04, Figures 40 to 42: 0 is the most sensitive setting of all three.
TEST_F(AS3935ThresholdTest, WritesZero) {
  this->component_.write_noise_level(0);
  EXPECT_EQ(this->bus_.regs[REG_THRESHOLD], 0x02);
  this->component_.write_watchdog_threshold(0);
  EXPECT_EQ(this->bus_.regs[REG_THRESHOLD], 0x00);
  this->component_.write_spike_rejection(0);
  EXPECT_EQ(this->bus_.regs[REG_LIGHTNING], 0xC0);
}

TEST_F(AS3935ThresholdTest, WritesTheMaximumAndIgnoresMore) {
  this->component_.write_noise_level(7);
  this->component_.write_watchdog_threshold(10);
  this->component_.write_spike_rejection(11);
  this->component_.write_noise_level(8);
  this->component_.write_watchdog_threshold(11);
  this->component_.write_spike_rejection(12);
  EXPECT_EQ(this->bus_.regs[REG_THRESHOLD], 0x7A);
  EXPECT_EQ(this->bus_.regs[REG_LIGHTNING], 0xCB);
}

}  // namespace esphome::as3935_i2c::testing
