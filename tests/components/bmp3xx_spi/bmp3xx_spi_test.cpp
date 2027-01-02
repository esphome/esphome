#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/bmp3xx_spi/bmp3xx_spi.h"

namespace esphome::bmp3xx_spi::testing {

// A BMP390 register file on the far side of the SPI bus. A read is the address with bit 7 set,
// one dummy byte from the sensor, then the registers.
class FakeBMP3XXBus final : public spi::SPIDelegate {
 public:
  std::array<uint8_t, 128> registers{};

  void begin_transaction() override { this->position_ = 0; }
  void end_transaction() override {}

  uint8_t transfer(uint8_t data) override {
    const size_t position = this->position_++;
    if (position == 0) {
      this->command_ = data;
      return 0;
    }
    if ((this->command_ & 0x80) == 0 || position == 1)
      return 0;
    return this->registers[(this->command_ & 0x7F) + position - 2];
  }

 protected:
  size_t position_{0};
  uint8_t command_{0};
};

// Reaches the protected members without a configured SPI bus
struct SPIClientAccess : spi::SPIClient {
  using spi::SPIClient::delegate_;
};
struct BMP3XXAccess : bmp3xx_base::BMP3XXComponent {
  using bmp3xx_base::BMP3XXComponent::read_byte;
  using bmp3xx_base::BMP3XXComponent::read_bytes;
};

struct Fixture {
  FakeBMP3XXBus bus;
  BMP3XXSPIComponent sensor;

  Fixture() {
    spi::SPIClient &client = this->sensor;
    client.*(&SPIClientAccess::delegate_) = &this->bus;
  }
};

TEST(BMP3XXSPITest, ReadByteSkipsDummyByte) {
  Fixture f;
  f.bus.registers[0x00] = 0x60;
  bmp3xx_base::BMP3XXComponent &base = f.sensor;

  uint8_t chip_id = 0;
  EXPECT_TRUE((base.*(&BMP3XXAccess::read_byte))(0x00, &chip_id));
  EXPECT_EQ(chip_id, 0x60);
}

TEST(BMP3XXSPITest, ReadBytesSkipsDummyByte) {
  Fixture f;
  f.bus.registers[0x04] = 0x11;
  f.bus.registers[0x05] = 0x22;
  f.bus.registers[0x06] = 0x33;
  bmp3xx_base::BMP3XXComponent &base = f.sensor;

  std::array<uint8_t, 3> data{};
  EXPECT_TRUE((base.*(&BMP3XXAccess::read_bytes))(0x04, data.data(), data.size()));
  EXPECT_EQ(data, (std::array<uint8_t, 3>{0x11, 0x22, 0x33}));
}

TEST(BMP3XXSPITest, ResetSeesPowerOnFlag) {
  Fixture f;
  f.bus.registers[0x10] = 0x01;  // EVENT, por_detected
  EXPECT_EQ(f.sensor.reset(), 1);
}

}  // namespace esphome::bmp3xx_spi::testing
