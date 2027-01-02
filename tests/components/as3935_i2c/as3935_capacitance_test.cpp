#include <gtest/gtest.h>

#include "esphome/components/as3935_i2c/as3935_i2c.h"

namespace esphome::as3935_i2c::testing {

static constexpr uint8_t REG_FREQ_DISP_IRQ = 0x08;

// Models the AS3935 register map: one byte per register, addressed by the first byte written.
class FakeBus : public i2c::I2CBus {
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

class AS3935CapacitanceTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(FakeBus::ADDRESS);
  }

  FakeBus bus_;
  I2CAS3935Component component_;
};

// AS3935 datasheet v1-04, Figure 23: TUN_CAP is REG0x08[3:0], the whole value in 8 pF steps.
TEST_F(AS3935CapacitanceTest, ReplacesThePreviousTuningCapacitor) {
  // The chip keeps its registers across an ESP restart, so an earlier value can still be set
  this->bus_.regs[REG_FREQ_DISP_IRQ] = 5;

  this->component_.write_capacitance(2);

  EXPECT_EQ(this->bus_.regs[REG_FREQ_DISP_IRQ] & 0x0F, 2);
  EXPECT_EQ(this->component_.read_capacitance(), 16);
}

TEST_F(AS3935CapacitanceTest, ClearsTheOscillatorDisplayBits) {
  this->bus_.regs[REG_FREQ_DISP_IRQ] = 0x80 | 15;  // DISP_LCO left on by an earlier antenna tuning run

  this->component_.write_capacitance(6);

  EXPECT_EQ(this->bus_.regs[REG_FREQ_DISP_IRQ], 6);
}

}  // namespace esphome::as3935_i2c::testing
