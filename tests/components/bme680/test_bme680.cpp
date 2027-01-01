#include <gtest/gtest.h>

#include <array>
#include <cmath>

#include "esphome/components/bme680/bme680.h"

namespace esphome::bme680::testing {

static constexpr uint8_t ADDRESS = 0x77;
static constexpr uint8_t CHIP_ID_REG = 0xD0;
static constexpr uint8_t VARIANT_ID_REG = 0xF0;
static constexpr uint8_t CTRL_GAS_1_REG = 0x71;
static constexpr uint8_t GAS_R_MSB_REG = 0x2A;  // BME680
static constexpr uint8_t GAS_R_LSB_REG = 0x2B;
static constexpr uint8_t GAS_HI_MSB_REG = 0x2C;  // BME688
static constexpr uint8_t GAS_HI_LSB_REG = 0x2D;
static constexpr uint8_t VARIANT_BME680 = 0x00;
static constexpr uint8_t VARIANT_BME688 = 0x01;

// Raw gas ADC 512 in gas range 4, with the valid and heater-stable bits set.
static constexpr uint8_t GAS_MSB = 512 >> 2;
static constexpr uint8_t GAS_LSB = 0x20 | 0x10 | 4;
// Bosch's formulas for that reading, with zeroed calibration: the BME688's "gas high"
// 1e6 * (262144 >> 4) / 4096, and the BME680's 1 / ((1 + 0.1 / 100) * 1.25e-7 * 16).
static constexpr float BME688_OHMS = 4000000.0f;
static constexpr float BME680_OHMS = 1.0f / (1.001f * 0.000000125f * 16.0f);

// The chip's registers behind an address pointer that moves on after every byte.
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size != 0) {
      this->pointer_ = data[0];
      for (size_t i = 1; i < size; i++)
        this->registers[this->pointer_++] = data[i];
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[this->pointer_++];
    return i2c::ERROR_OK;
  }

  std::array<uint8_t, 256> registers{};

 protected:
  uint8_t pointer_{0};
};

class BME680GasTest : public ::testing::Test {
 protected:
  void start_(uint8_t variant) {
    this->bus_.registers[CHIP_ID_REG] = 0x61;
    this->bus_.registers[VARIANT_ID_REG] = variant;
    this->sensor_.set_i2c_bus(&this->bus_);
    this->sensor_.set_i2c_address(ADDRESS);
    this->sensor_.set_heater(320, 150);
    this->sensor_.set_gas_resistance_sensor(&this->gas_);
    this->sensor_.setup();
    ASSERT_FALSE(this->sensor_.is_failed());
  }

  void read_() { this->sensor_.read_data_(); }

  RegisterBus bus_;
  BME680Component sensor_;
  sensor::Sensor gas_;
};

TEST_F(BME680GasTest, BME688ReadsTheGasHighRegisters) {
  this->start_(VARIANT_BME688);
  EXPECT_EQ((this->bus_.registers[CTRL_GAS_1_REG] >> 4) & 0b11, 2);  // run_gas for the BME688
  // The BME680 registers hold an invalid reading, so reading them would publish NAN.
  this->bus_.registers[GAS_HI_MSB_REG] = GAS_MSB;
  this->bus_.registers[GAS_HI_LSB_REG] = GAS_LSB;
  this->read_();
  EXPECT_NEAR(this->gas_.state, BME688_OHMS, 1.0f);
}

TEST_F(BME680GasTest, BME680ReadsTheGasRegisters) {
  this->start_(VARIANT_BME680);
  EXPECT_EQ((this->bus_.registers[CTRL_GAS_1_REG] >> 4) & 0b11, 1);  // run_gas for the BME680
  this->bus_.registers[GAS_R_MSB_REG] = GAS_MSB;
  this->bus_.registers[GAS_R_LSB_REG] = GAS_LSB;
  // A different valid reading (raw 256, range 2) in the BME688 registers must be ignored.
  this->bus_.registers[GAS_HI_MSB_REG] = 256 >> 2;
  this->bus_.registers[GAS_HI_LSB_REG] = 0x20 | 0x10 | 2;
  this->read_();
  EXPECT_NEAR(this->gas_.state, BME680_OHMS, 1.0f);
}

TEST_F(BME680GasTest, BME688InvalidReadingPublishesNan) {
  this->start_(VARIANT_BME688);
  this->bus_.registers[GAS_HI_MSB_REG] = GAS_MSB;
  this->bus_.registers[GAS_HI_LSB_REG] = 0x10 | 4;  // heater stable, gas not valid
  this->bus_.registers[GAS_R_LSB_REG] = GAS_LSB;    // a valid-looking BME680 reading must be ignored
  this->read_();
  EXPECT_TRUE(std::isnan(this->gas_.state));
}

}  // namespace esphome::bme680::testing
