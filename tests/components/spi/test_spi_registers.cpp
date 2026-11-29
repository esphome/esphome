#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/spi/spi.h"

namespace esphome::spi::testing {

/// Records each transaction as text: "[" on begin, each byte sent as two hex digits, "]" on end.
class RecordingDelegate : public SPIDelegate {
 public:
  uint8_t transfer(uint8_t data) override {
    this->log_ += hex(data);
    return this->reply_++;
  }
  void begin_transaction() override { this->log_ += "["; }
  void end_transaction() override { this->log_ += "]"; }

  const std::string &log() const { return this->log_; }

 protected:
  static std::string hex(uint8_t byte) {
    static constexpr char DIGITS[] = "0123456789abcdef";
    return {DIGITS[byte >> 4], DIGITS[byte & 0x0F]};
  }

  std::string log_;
  uint8_t reply_{0x40};
};

class TestDevice : public SPIDevice<BIT_ORDER_MSB_FIRST, CLOCK_POLARITY_LOW, CLOCK_PHASE_LEADING, DATA_RATE_1MHZ> {
 public:
  explicit TestDevice(SPIDelegate *delegate) { this->delegate_ = delegate; }
};

TEST(SPIRegisterHelpers, ReadRegister) {
  RecordingDelegate delegate;
  TestDevice device(&delegate);
  // The address byte gets reply 0x40, the data byte 0x41
  EXPECT_EQ(device.read_register(0x8F), 0x41);
  EXPECT_EQ(delegate.log(), "[8f00]");
}

TEST(SPIRegisterHelpers, ReadRegisters) {
  RecordingDelegate delegate;
  TestDevice device(&delegate);
  uint8_t data[3]{};
  device.read_registers(0xA8, data, sizeof(data));
  EXPECT_EQ(delegate.log(), "[a8000000]");
  EXPECT_EQ(std::vector<uint8_t>(data, data + 3), (std::vector<uint8_t>{0x41, 0x42, 0x43}));
}

TEST(SPIRegisterHelpers, WriteRegister) {
  RecordingDelegate delegate;
  TestDevice device(&delegate);
  device.write_register(0x81, 0x5A);
  EXPECT_EQ(delegate.log(), "[815a]");
}

TEST(SPIRegisterHelpers, WriteRegisters) {
  RecordingDelegate delegate;
  TestDevice device(&delegate);
  static constexpr uint8_t DATA[] = {0x12, 0x34, 0x56};
  device.write_registers(0x86, DATA, sizeof(DATA));
  device.write_registers(0x06, DATA, 0);
  EXPECT_EQ(delegate.log(), "[86123456][06]");
}

}  // namespace esphome::spi::testing
