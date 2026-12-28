#include <gtest/gtest.h>

#include "esphome/components/pi4ioe5v6408/pi4ioe5v6408.h"

namespace esphome::pi4ioe5v6408::testing {

static constexpr uint8_t REG_IO_DIR = 0x03;
static constexpr uint8_t REG_INTERRUPT_MASK = 0x11;

// Models the PI4IOE5V6408 register map: one byte per register, addressed by the first byte written.
class FakeBus : public i2c::I2CBus {
 public:
  static constexpr uint8_t ADDRESS = 0x43;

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

  uint8_t regs[0x14]{};
};

class PI4IOE5V6408Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(FakeBus::ADDRESS);
    this->int_pin_.set_inverted(true);  // INT released
  }

  void setup_pin_(uint8_t number, gpio::Flags flags) {
    PI4IOE5V6408GPIOPin pin;
    pin.set_parent(&this->component_);
    pin.set_pin(number);
    pin.set_flags(flags);
    pin.setup();
  }

  FakeBus bus_;
  PI4IOE5V6408Component component_;
  InternalGPIOPin int_pin_;  // digital_read() returns the inverted flag on the host
};

// Datasheet, register 11h: a 0 lets the pin assert INT, a 1 disables its interrupt.
TEST_F(PI4IOE5V6408Test, InterruptMaskLetsInputsAssertInt) {
  this->component_.set_interrupt_pin(&this->int_pin_);
  this->component_.setup();
  ASSERT_FALSE(this->component_.is_failed());

  this->setup_pin_(0, gpio::FLAG_OUTPUT);
  this->setup_pin_(1, gpio::FLAG_INPUT);
  this->setup_pin_(2, gpio::FLAG_INPUT | gpio::FLAG_PULLUP);

  EXPECT_EQ(this->bus_.regs[REG_IO_DIR], 0x01);
  EXPECT_EQ(this->bus_.regs[REG_INTERRUPT_MASK] & 0x06, 0x00) << "the input pins must not be masked";
  EXPECT_EQ(this->bus_.regs[REG_INTERRUPT_MASK], 0x01);
}

TEST_F(PI4IOE5V6408Test, InterruptMaskIsNotWrittenWithoutAnInterruptPin) {
  this->bus_.regs[REG_INTERRUPT_MASK] = 0xA5;
  this->component_.setup();

  this->setup_pin_(1, gpio::FLAG_INPUT);

  EXPECT_EQ(this->bus_.regs[REG_INTERRUPT_MASK], 0xA5);
}

}  // namespace esphome::pi4ioe5v6408::testing
