#include <gtest/gtest.h>

#include <string>

#include "esphome/components/spi/spi.h"
#include "esphome/core/helpers.h"

namespace esphome::spi::testing {

/// Records each chip-select window as text: "[" on begin, each byte sent as two hex digits, "]" on end. Replies
/// count up from 0x40.
class RecordingDelegate : public SPIDelegate {
 public:
  uint8_t transfer(uint8_t data) override {
    this->log_ += format_hex_char(data >> 4);
    this->log_ += format_hex_char(data & 0x0F);
    return this->reply_++;
  }
  void begin_transaction() override { this->log_ += '['; }
  void end_transaction() override { this->log_ += ']'; }

  const std::string &log() const { return this->log_; }

 protected:
  std::string log_;
  uint8_t reply_{0x40};
};

class TestDevice : public SPIDevice<BIT_ORDER_MSB_FIRST, CLOCK_POLARITY_LOW, CLOCK_PHASE_LEADING, DATA_RATE_1MHZ> {
 public:
  explicit TestDevice(SPIDelegate *delegate) { this->delegate_ = delegate; }
};

TEST(SPIRegisterHelpers, SendsTheHeaderAsGivenInOneWindow) {
  RecordingDelegate delegate;
  TestDevice device(&delegate);
  static constexpr uint8_t DATA[] = {0x12, 0x34, 0x56};
  uint8_t data[3]{};

  // The header byte gets reply 0x40, the data byte 0x41
  EXPECT_EQ(device.read_register(0x8F), 0x41);
  device.read_registers(0xA8, data, sizeof(data));
  EXPECT_EQ(data[0], 0x43);
  EXPECT_EQ(data[2], 0x45);
  device.write_register(0x81, 0x5A);
  device.write_registers(0x86, DATA, sizeof(DATA));
  device.write_registers(0x06, DATA, 0);
  EXPECT_EQ(delegate.log(), "[8f00][a8000000][815a][86123456][06]");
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
  EXPECT_EQ(delegate.log(), "[030e00][1d0740000000][022b5a][0d07401234]");
}

}  // namespace esphome::spi::testing
