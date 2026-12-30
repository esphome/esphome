#include <gtest/gtest.h>

#include "esphome/components/as3935_i2c/as3935_i2c.h"

namespace esphome::as3935_i2c::testing {

static constexpr uint8_t REG_INT_MASK_ANT = 0x03;

// Models the AS3935 register map: one byte per register, addressed by the first byte written.
class DivRatioBus : public i2c::I2CBus {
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

class AS3935DivRatioTest : public ::testing::TestWithParam<uint8_t> {
 protected:
  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(DivRatioBus::ADDRESS);
  }

  DivRatioBus bus_;
  I2CAS3935Component component_;
};

// AS3935 datasheet v1-04, Figure 23: LCO_FDIV is REG0x03[7:6], 0 = 16, 1 = 32, 2 = 64, 3 = 128.
TEST_P(AS3935DivRatioTest, WritesEveryAllowedRatio) {
  this->component_.write_div_ratio(GetParam());

  EXPECT_EQ(this->component_.read_div_ratio(), GetParam());
}

INSTANTIATE_TEST_SUITE_P(AllowedRatios, AS3935DivRatioTest, ::testing::Values(16, 32, 64, 128));

}  // namespace esphome::as3935_i2c::testing
