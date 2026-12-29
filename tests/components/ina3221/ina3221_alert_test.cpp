#include <gtest/gtest.h>

#include "esphome/components/ina3221/ina3221.h"

namespace esphome::ina3221::testing {

// Models the INA3221 register map: 16-bit big-endian registers addressed by the first byte written.
class FakeBus : public i2c::I2CBus {
 public:
  static constexpr uint8_t ADDRESS = 0x40;

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(address, ADDRESS);
    if (write_count == 0)
      return i2c::ERROR_OK;
    uint8_t reg = write_buffer[0];
    if (write_count == 3) {
      this->regs[reg] = (write_buffer[1] << 8) | write_buffer[2];
      this->written[reg] = true;
    }
    if (read_count == 2) {
      read_buffer[0] = this->regs[reg] >> 8;
      read_buffer[1] = this->regs[reg] & 0xFF;
    }
    return i2c::ERROR_OK;
  }

  uint16_t regs[0x20]{};
  bool written[0x20]{};
};

class INA3221AlertTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(FakeBus::ADDRESS);
    this->component_.set_config_register(0x7127);
  }

  FakeBus bus_;
  INA3221Component component_;
};

// SBOS576C, Table 8-1: the critical and warning limits of each channel are interleaved,
// 07h/08h for channel 1, 09h/0Ah for channel 2 and 0Bh/0Ch for channel 3.
TEST_F(INA3221AlertTest, LimitsGoToTheirChannelRegisters) {
  this->component_.set_critical_limit(0, 0x1008);
  this->component_.set_warning_limit(0, 0x1010);
  this->component_.set_critical_limit(1, 0x2008);
  this->component_.set_warning_limit(1, 0x2010);
  this->component_.set_critical_limit(2, 0x3008);
  this->component_.set_warning_limit(2, 0x3010);
  this->component_.setup();
  ASSERT_FALSE(this->component_.is_failed());

  EXPECT_EQ(this->bus_.regs[0x07], 0x1008) << "channel 1 critical";
  EXPECT_EQ(this->bus_.regs[0x08], 0x1010) << "channel 1 warning";
  EXPECT_EQ(this->bus_.regs[0x09], 0x2008) << "channel 2 critical";
  EXPECT_EQ(this->bus_.regs[0x0A], 0x2010) << "channel 2 warning";
  EXPECT_EQ(this->bus_.regs[0x0B], 0x3008) << "channel 3 critical";
  EXPECT_EQ(this->bus_.regs[0x0C], 0x3010) << "channel 3 warning";
}

TEST_F(INA3221AlertTest, UnsetLimitsAreNotWritten) {
  this->component_.set_warning_limit(1, 0x2010);
  this->component_.setup();
  ASSERT_FALSE(this->component_.is_failed());

  EXPECT_EQ(this->bus_.regs[0x0A], 0x2010) << "channel 2 warning";
  for (uint8_t reg : {0x07, 0x08, 0x09, 0x0B, 0x0C}) {
    EXPECT_FALSE(this->bus_.written[reg]) << "register 0x" << std::hex << int(reg);
  }
}

}  // namespace esphome::ina3221::testing
