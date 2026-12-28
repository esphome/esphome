#include <cstdint>
#include <vector>

#include "../common.h"

namespace esphome::bl0940::testing {

namespace {

class BL0940SetupTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_uart_parent(&this->uart_);
    this->sut_.set_voltage_reference(17158.0f);
    this->sut_.set_current_reference(274013.0f);
    this->sut_.set_power_reference(713.0f);
    this->sut_.set_energy_reference(6120.0f);
  }

  FakeUART uart_;
  BL0940 sut_;
};

// Legacy mode: the same frames as always
TEST_F(BL0940SetupTest, LegacyWriteCommand) {
  this->sut_.set_write_command(0xA0);
  this->sut_.setup();
  const std::vector<uint8_t> expected{
      0xA0, 0x19, 0x5A, 0x5A, 0x5A, 0x38,  // SOFT_RESET = 0x5A5A5A
      0xA0, 0x1A, 0x55, 0x00, 0x00, 0xF0,  // USR_WRPROT = 0x55
      0xA0, 0x18, 0x00, 0x10, 0x00, 0x37,  // MODE = 0x1000
      0xA0, 0x1B, 0xFF, 0x47, 0x00, 0xFE,  // TPS_CTRL = 0x47FF
      0xA0, 0x10, 0x1C, 0x18, 0x00, 0x1B,  // I_FAST_RMS_CTRL = 0x181C
  };
  EXPECT_EQ(this->uart_.tx, expected);
}

// Datasheet V1.1 section 3.2.3: the checksum is ~(0xA8 + ADDR + DATA_L + DATA_M + DATA_H), so it
// changes with the write command; a frame with a wrong checksum is discarded (section 3.2.6)
TEST_F(BL0940SetupTest, DatasheetWriteCommand) {
  this->sut_.set_write_command(0xA8);
  this->sut_.setup();
  const std::vector<uint8_t> expected{
      0xA8, 0x19, 0x5A, 0x5A, 0x5A, 0x30,  // SOFT_RESET = 0x5A5A5A
      0xA8, 0x1A, 0x55, 0x00, 0x00, 0xE8,  // USR_WRPROT = 0x55
      0xA8, 0x18, 0x00, 0x10, 0x00, 0x2F,  // MODE = 0x1000
      0xA8, 0x1B, 0xFF, 0x47, 0x00, 0xF6,  // TPS_CTRL = 0x47FF
      0xA8, 0x10, 0x1C, 0x18, 0x00, 0x13,  // I_FAST_RMS_CTRL = 0x181C
  };
  EXPECT_EQ(this->uart_.tx, expected);
}

}  // namespace

}  // namespace esphome::bl0940::testing
