#include <gtest/gtest.h>

#include <array>

#include "esphome/components/mcp4461/mcp4461.h"

namespace esphome::mcp4461::testing {

/// The 16 x 9-bit memory of the chip. The command byte holds the address in bits 7:4, the command in
/// bits 3:2 and data bit D8 in bit 0; a read returns the location addressed by the last command byte.
class MemoryBus final : public i2c::I2CBus {
 public:
  static constexpr uint8_t STATUS = 0x05;

  MemoryBus() { this->memory[STATUS] = 0x182; }  // D8, D7 and bit 1 always read 1

  std::array<uint16_t, 16> memory{};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (size != 0) {
      this->address_ = data[0] >> 4;
      const uint8_t command = (data[0] >> 2) & 0b11;
      if (command == 0b00 && size == 2)
        this->memory[this->address_] = ((data[0] & 1) << 8) | data[1];
    }
    if (out_size == 2) {
      out[0] = this->memory[this->address_] >> 8;
      out[1] = this->memory[this->address_] & 0xFF;
    }
    return i2c::ERROR_OK;
  }

 protected:
  uint8_t address_{0};
};

class Mcp4461EepromTest : public ::testing::Test {
 protected:
  MemoryBus bus_;
  Mcp4461Component chip_{false, false, false, false};

  void SetUp() override { this->chip_.set_i2c_bus(&this->bus_); }
};

// Datasheet table 4-1: the general purpose EEPROM is at addresses 0Bh to 0Fh

TEST_F(Mcp4461EepromTest, WritesFirstLocationToItsAddress) {
  EXPECT_TRUE(this->chip_.set_eeprom_value(Mcp4461EepromLocation::MCP4461_EEPROM_0, 0x23));
  EXPECT_EQ(this->bus_.memory[0x0B], 0x23);
  EXPECT_EQ(this->bus_.memory[0x00], 0);  // volatile wiper 0
  EXPECT_EQ(this->bus_.memory[0x01], 0);  // volatile wiper 1
}

TEST_F(Mcp4461EepromTest, WritesLastLocationWithNinthBit) {
  EXPECT_TRUE(this->chip_.set_eeprom_value(Mcp4461EepromLocation::MCP4461_EEPROM_4, 0x1A5));
  EXPECT_EQ(this->bus_.memory[0x0F], 0x1A5);
  EXPECT_EQ(this->bus_.memory[0x04], 0);  // TCON0
}

TEST_F(Mcp4461EepromTest, ReadsEachLocationFromItsAddress) {
  for (uint8_t i = 0; i < 5; i++)
    this->bus_.memory[0x0B + i] = 0x100 + i;
  for (uint8_t i = 0; i < 5; i++)
    EXPECT_EQ(this->chip_.get_eeprom_value(static_cast<Mcp4461EepromLocation>(i)), 0x100 + i);
}

}  // namespace esphome::mcp4461::testing
