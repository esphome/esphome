#include <gtest/gtest.h>

#include <string>

#include "esphome/components/spi/spi.h"
#include "esphome/core/helpers.h"

namespace esphome::spi::testing {

/// Records each delegate call inside "[" (begin) and "]" (end): "b(..)" for a single byte, "W(..)" for write_array,
/// "T(..)" for an array transfer and "R(n)" for read_array, with the bytes sent in hex. Replies count up from 0x40.
class RecordingDelegate : public SPIDelegate {
 public:
  using SPIDelegate::transfer;
  uint8_t transfer(uint8_t data) override {
    this->record_('b', &data, 1);
    return this->reply_++;
  }
  void transfer(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) override {
    this->record_('T', txbuf, length);
    for (size_t i = 0; i != length; i++)
      rxbuf[i] = this->reply_++;
  }
  void write_array(const uint8_t *ptr, size_t length) override { this->record_('W', ptr, length); }
  void read_array(uint8_t *ptr, size_t length) override {
    // Lengths stay below 10 in these tests
    this->log_ += "R(";
    this->log_ += static_cast<char>('0' + length);
    this->log_ += ')';
    for (size_t i = 0; i != length; i++)
      ptr[i] = this->reply_++;
  }
  void begin_transaction() override { this->log_ += '['; }
  void end_transaction() override { this->log_ += ']'; }

  const std::string &log() const { return this->log_; }

 protected:
  void record_(char kind, const uint8_t *data, size_t length) {
    this->log_ += kind;
    this->log_ += '(';
    for (size_t i = 0; i != length; i++) {
      this->log_ += format_hex_char(data[i] >> 4);
      this->log_ += format_hex_char(data[i] & 0x0F);
    }
    this->log_ += ')';
  }

  std::string log_;
  uint8_t reply_{0x40};
};

class TestDevice : public SPIDevice<BIT_ORDER_MSB_FIRST, CLOCK_POLARITY_LOW, CLOCK_PHASE_LEADING, DATA_RATE_1MHZ> {
 public:
  explicit TestDevice(SPIDelegate *delegate) { this->delegate_ = delegate; }
};

// A single register is one transfer; the header and the data of a multi-register access share one chip-select window
TEST(SPIRegisterHelpers, OneByteAddress) {
  RecordingDelegate delegate;
  TestDevice device(&delegate);
  static constexpr uint8_t DATA[] = {0x12, 0x34, 0x56};
  uint8_t data[3]{};

  // The address byte gets reply 0x40, the data byte 0x41
  EXPECT_EQ(device.read_register(0x8F), 0x41);
  device.read_registers(0xA8, data, sizeof(data));
  EXPECT_EQ(data[0], 0x42);
  EXPECT_EQ(data[2], 0x44);
  device.write_register(0x81, 0x5A);
  device.write_registers(0x86, DATA, sizeof(DATA));
  device.write_registers(0x06, DATA, 0);
  EXPECT_EQ(delegate.log(), "[T(8f00)][W(a8)R(3)][W(815a)][W(86)W(123456)][W(06)W()]");
}

TEST(SPIRegisterHelpers, MultiByteHeader) {
  RecordingDelegate delegate;
  TestDevice device(&delegate);
  static constexpr uint8_t DATA[] = {0x12, 0x34};
  uint8_t data[2]{};

  // A command and an address, as on the MCP2515, and a 16-bit address with a status byte, as on the SX126x
  EXPECT_EQ(device.read_register({0x03, 0x0E}), 0x42);
  device.read_registers({0x1D, 0x07, 0x40, 0x00}, data, sizeof(data));
  device.write_register({0x02, 0x2B}, 0x5A);
  device.write_registers({0x0D, 0x07, 0x40}, DATA, sizeof(DATA));
  EXPECT_EQ(delegate.log(), "[T(030e00)][W(1d074000)R(2)][W(022b5a)][W(0d0740)W(1234)]");
}

}  // namespace esphome::spi::testing
