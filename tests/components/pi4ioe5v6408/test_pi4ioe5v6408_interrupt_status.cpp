#include <gtest/gtest.h>

#include "esphome/components/pi4ioe5v6408/pi4ioe5v6408.h"

namespace esphome::pi4ioe5v6408::testing {

static constexpr uint8_t REG_IN_DEFAULT_STATE = 0x09;
static constexpr uint8_t REG_INTERRUPT_STATUS = 0x13;

// Models the PI4IOE5V6408 register map, one byte per register addressed by the first byte written, and the
// Interrupt Status register (13h) as the datasheet describes it: a bit is set when its input changes to the
// value opposite to the Input Default State register (09h), and the register is cleared when it is read.
class FakeBus : public i2c::I2CBus {
 public:
  static constexpr uint8_t ADDRESS = 0x43;
  static constexpr uint8_t REG_IN_STATE = 0x0F;

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(address, ADDRESS);
    if (write_count == 0)
      return i2c::ERROR_OK;
    uint8_t reg = write_buffer[0];
    for (size_t i = 1; i < write_count; i++, reg++) {
      if (reg == REG_IN_STATE || reg == REG_INTERRUPT_STATUS)
        continue;  // read only
      this->regs[reg] = write_buffer[i];
      if (reg == REG_IN_DEFAULT_STATE)
        this->update_status_();
    }
    for (size_t i = 0; i < read_count; i++, reg++) {
      read_buffer[i] = this->regs[reg];
      if (reg == REG_INTERRUPT_STATUS) {
        this->regs[reg] = 0;
        this->status_reads++;
      }
    }
    return i2c::ERROR_OK;
  }

  void set_inputs(uint8_t value) {
    this->regs[REG_IN_STATE] = value;
    this->update_status_();
  }

  uint8_t regs[0x14]{};
  int status_reads{0};

 protected:
  void update_status_() {
    const uint8_t away = this->regs[REG_IN_STATE] ^ this->regs[REG_IN_DEFAULT_STATE];
    this->regs[REG_INTERRUPT_STATUS] |= away & ~this->away_;
    this->away_ = away;
  }

  uint8_t away_{0};
};

class PI4IOE5V6408InterruptStatusTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(FakeBus::ADDRESS);
    this->int_pin_.set_inverted(true);  // INT released
  }

  void setup_input_(uint8_t number) {
    PI4IOE5V6408GPIOPin pin;
    pin.set_parent(&this->component_);
    pin.set_pin(number);
    pin.set_flags(gpio::FLAG_INPUT);
    pin.setup();
  }

  // Reads one pin the way an entity does in a loop pass, then ends the pass so the next read goes to the chip.
  bool read_(uint8_t number) {
    const bool value = this->component_.digital_read(number);
    this->component_.loop();
    return value;
  }

  FakeBus bus_;
  PI4IOE5V6408Component component_;
  InternalGPIOPin int_pin_;  // digital_read() returns the inverted flag on the host
};

// Datasheet, register 13h: "This bit is cleared and the INT pin is de-asserted upon read of this register."
TEST_F(PI4IOE5V6408InterruptStatusTest, ReadReleasesInt) {
  this->component_.set_interrupt_pin(&this->int_pin_);
  this->component_.setup();
  this->setup_input_(1);

  this->bus_.set_inputs(0x02);
  ASSERT_EQ(this->bus_.regs[REG_INTERRUPT_STATUS], 0x02);

  EXPECT_TRUE(this->read_(1));
  EXPECT_EQ(this->bus_.regs[REG_INTERRUPT_STATUS], 0x00) << "INT stays asserted";
}

// Datasheet, register 13h: the bit is set when the input changes to the value opposite to the default state
// (09h). A button that is pressed and released must interrupt on both edges.
TEST_F(PI4IOE5V6408InterruptStatusTest, ReturnToPreviousLevelInterrupts) {
  this->component_.set_interrupt_pin(&this->int_pin_);
  this->component_.setup();
  this->setup_input_(1);

  this->bus_.set_inputs(0x02);
  EXPECT_TRUE(this->read_(1));
  EXPECT_EQ(this->bus_.regs[REG_IN_DEFAULT_STATE] & 0x02, 0x02);

  this->bus_.set_inputs(0x00);
  EXPECT_EQ(this->bus_.regs[REG_INTERRUPT_STATUS], 0x02) << "release gave no interrupt";
  EXPECT_FALSE(this->read_(1));
  EXPECT_EQ(this->bus_.regs[REG_INTERRUPT_STATUS], 0x00);

  this->bus_.set_inputs(0x02);
  EXPECT_EQ(this->bus_.regs[REG_INTERRUPT_STATUS], 0x02) << "second press gave no interrupt";
  EXPECT_TRUE(this->read_(1));
}

TEST_F(PI4IOE5V6408InterruptStatusTest, PollingLeavesInterruptRegistersAlone) {
  this->component_.setup();
  this->setup_input_(1);

  this->bus_.set_inputs(0x02);
  EXPECT_TRUE(this->read_(1));
  this->bus_.set_inputs(0x00);
  EXPECT_FALSE(this->read_(1));

  EXPECT_EQ(this->bus_.status_reads, 0);
  EXPECT_EQ(this->bus_.regs[REG_IN_DEFAULT_STATE], 0x00);
}

}  // namespace esphome::pi4ioe5v6408::testing
