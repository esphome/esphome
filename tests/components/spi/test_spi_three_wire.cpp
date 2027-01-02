#include <gtest/gtest.h>

#include <tuple>
#include <vector>

#include "esphome/components/spi/spi.h"

namespace esphome::spi::testing {

/// A device with one data line: takes a header, then answers with the bytes that follow it.
struct SharedLine {
  SPIMode mode{MODE0};
  SPIBitOrder bit_order{BIT_ORDER_MSB_FIRST};
  size_t header_bits{8};
  std::vector<uint8_t> answer;

  bool clock{false};
  bool level{false};
  bool host_drives{true};
  bool device_drives{false};
  bool conflict{false};
  bool is_selected{false};
  size_t mode_changes{0};
  size_t bits{0};
  uint32_t received{0};

  bool idle_clock() const { return this->mode == MODE2 || this->mode == MODE3; }
  bool samples_first() const { return this->mode == MODE0 || this->mode == MODE2; }
  void check() { this->conflict |= this->device_drives && this->host_drives; }
  void answer_if_due() {
    this->device_drives = this->is_selected && this->bits >= this->header_bits;
    this->check();
  }
  void select(bool value) {
    this->is_selected = value;
    this->device_drives = false;
    if (!value)
      return;
    this->bits = 0;
    this->received = 0;
    if (this->samples_first())
      this->answer_if_due();
  }
  bool read() const {
    if (this->host_drives)
      return this->level;
    if (!this->device_drives)
      return true;
    const size_t bit = this->bits - this->header_bits;
    const size_t shift = this->bit_order == BIT_ORDER_MSB_FIRST ? 7 - bit % 8 : bit % 8;
    return bit / 8 < this->answer.size() && (this->answer[bit / 8] >> shift) & 1;
  }
  void sample() {
    if (this->device_drives)
      return;
    this->conflict |= !this->host_drives;
    if (this->bit_order == BIT_ORDER_MSB_FIRST) {
      this->received = this->received << 1 | this->read();
    } else {
      this->received |= static_cast<uint32_t>(this->read()) << this->bits;
    }
  }
  void set_clock(bool value) {
    if (value == this->clock)
      return;
    this->clock = value;
    if (!this->is_selected)
      return;
    const bool is_leading = value != this->idle_clock();
    if (is_leading == this->samples_first())
      this->sample();
    if (!is_leading)
      this->bits++;
    if (is_leading != this->samples_first())
      this->answer_if_due();
  }
};

class LinePin : public GPIOPin {
 public:
  LinePin(SharedLine &line, bool is_clock) : line_(line), is_clock_(is_clock) {}
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {
    if (this->is_clock_)
      return;
    EXPECT_TRUE(flags == (gpio::FLAG_INPUT | gpio::FLAG_PULLUP) || flags == this->get_flags());
    this->line_.host_drives = (flags & gpio::FLAG_OUTPUT) != 0;
    this->line_.mode_changes++;
    this->line_.check();
  }
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT | gpio::FLAG_OPEN_DRAIN | gpio::FLAG_PULLUP; }
  bool digital_read() override { return this->line_.read(); }
  void digital_write(bool value) override {
    if (this->is_clock_) {
      this->line_.set_clock(value);
    } else {
      this->line_.level = value;
      this->line_.conflict |= !this->line_.host_drives;  // Drives the line on some chips, also as an input
    }
  }

 protected:
  SharedLine &line_;
  bool is_clock_;
};

class SelectPin : public LinePin {
 public:
  explicit SelectPin(SharedLine &line) : LinePin(line, false) {}
  void pin_mode(gpio::Flags flags) override {}
  void digital_write(bool value) override { this->line_.select(!value); }
};

class ThreeWireDevice : public SPIDevice<BIT_ORDER_MSB_FIRST, CLOCK_POLARITY_LOW, CLOCK_PHASE_LEADING, DATA_RATE_1MHZ> {
};

class SPIThreeWire : public ::testing::TestWithParam<std::tuple<SPIMode, SPIBitOrder>> {
 protected:
  void SetUp() override {
    std::tie(this->line_.mode, this->line_.bit_order) = GetParam();
    this->bus_.set_clk(&this->clk_);
    this->bus_.set_mosi(&this->data_);
    this->bus_.call();
    this->device_.set_spi_parent(&this->bus_);
    this->device_.set_cs_pin(&this->cs_);
    this->device_.set_mode(this->line_.mode);
    this->device_.set_bit_order(this->line_.bit_order);
    this->device_.set_three_wire(true);
    this->device_.spi_setup();
  }
  void TearDown() override {
    EXPECT_FALSE(this->line_.conflict);
    EXPECT_TRUE(this->line_.host_drives);  // For the other devices of the bus
    this->device_.spi_teardown();
  }

  SharedLine line_;
  LinePin clk_{line_, true};
  LinePin data_{line_, false};
  SelectPin cs_{line_};
  SPIComponent bus_;
  ThreeWireDevice device_;
};

TEST_P(SPIThreeWire, ReadsRegisters) {
  uint8_t received[2]{};
  this->line_.answer = {0xA5, 0x3C};
  this->device_.read_registers(0x96, received, sizeof(received));
  EXPECT_EQ(this->line_.received, 0x96);
  EXPECT_EQ(received[0], 0xA5);
  EXPECT_EQ(received[1], 0x3C);
  EXPECT_EQ(this->device_.read_register(0x17), 0xA5);
  EXPECT_EQ(this->line_.received, 0x17);
}

TEST_P(SPIThreeWire, ReadsWithoutAHeader) {
  this->line_.header_bits = 0;
  this->line_.answer = {0xA5};
  this->device_.enable();
  EXPECT_EQ(this->device_.read_byte(), 0xA5);
  this->device_.disable();
}

TEST_P(SPIThreeWire, ReadsAfterAHeaderOfNineBits) {
  uint8_t received{};
  this->line_.header_bits = 9;
  this->line_.answer = {0xA5};
  this->device_.enable();
  this->device_.write(0x155, 9);
  this->device_.write(0, 0);  // It already answers
  this->device_.read_array(&received, 1);
  this->device_.disable();
  EXPECT_EQ(this->line_.received, 0x155);
  EXPECT_EQ(received, 0xA5);
}

TEST_P(SPIThreeWire, WritesAllBytes) {
  this->line_.header_bits = 17;  // It does not answer a write
  this->device_.enable();
  this->device_.write_byte(0x12);
  this->device_.write_byte(0x34);
  this->device_.disable();
  EXPECT_EQ(this->line_.received, this->line_.bit_order == BIT_ORDER_MSB_FIRST ? 0x1234 : 0x3412);
}

TEST_P(SPIThreeWire, ReadsAfterAHeaderOfSeveralBytes) {
  static constexpr uint8_t HEADER[]{0x12, 0x34, 0x56};
  uint8_t received{};
  this->line_.header_bits = 24;
  this->line_.answer = {0xA5};
  this->device_.enable();
  const size_t mode_changes = this->line_.mode_changes;
  this->device_.write_array(HEADER, sizeof(HEADER));
  EXPECT_EQ(this->line_.mode_changes - mode_changes, 2);  // Driven once for the header and released at its end
  this->device_.read_array(&received, 1);
  this->device_.disable();
  EXPECT_EQ(this->line_.received, this->line_.bit_order == BIT_ORDER_MSB_FIRST ? 0x123456 : 0x563412);
  EXPECT_EQ(received, 0xA5);
}

TEST_P(SPIThreeWire, RefusesToSendAndReceiveAtOnce) {
  uint8_t data[]{0x12};
  this->device_.enable();
  this->device_.transfer_array(data, sizeof(data));
  EXPECT_EQ(this->line_.bits, 0);
  EXPECT_EQ(data[0], 0);
  this->device_.disable();
}

TEST_P(SPIThreeWire, LeavesANormalDeviceAlone) {
  this->line_.header_bits = 17;  // It does not answer
  ThreeWireDevice normal;
  normal.set_spi_parent(&this->bus_);
  normal.set_cs_pin(&this->cs_);
  normal.set_mode(this->line_.mode);
  normal.set_bit_order(this->line_.bit_order);
  normal.spi_setup();
  uint8_t data[]{0x12, 0x34};
  normal.enable();
  normal.transfer_array(data, sizeof(data));
  EXPECT_TRUE(this->line_.host_drives);
  normal.disable();
  normal.spi_teardown();
  EXPECT_EQ(this->line_.received, this->line_.bit_order == BIT_ORDER_MSB_FIRST ? 0x1234 : 0x3412);
  EXPECT_EQ(data[0], 0);  // Read from the MISO pin, which this bus does not have
}

INSTANTIATE_TEST_SUITE_P(Modes, SPIThreeWire,
                         ::testing::Combine(::testing::Values(MODE0, MODE1, MODE2, MODE3),
                                            ::testing::Values(BIT_ORDER_MSB_FIRST, BIT_ORDER_LSB_FIRST)));

}  // namespace esphome::spi::testing
