#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

#include "esphome/components/ee895/ee895.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::ee895::testing {
namespace {

constexpr uint8_t ADDRESS = 0x5F;
constexpr uint16_t TEMPERATURE_REG = 0x03EA;
constexpr uint16_t CO2_REG = 0x0424;
constexpr uint16_t PRESSURE_REG = 0x04B0;

// Answers Modbus "read holding registers" requests with a FLOAT32 (low register first, as in the
// user manual's example) and a Modbus CRC that includes the device address.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size == 7) {
      this->reg_ = encode_uint16(data[1], data[2]);
      return i2c::ERROR_OK;
    }
    if (size != 0 || out_size != 8)
      return i2c::ERROR_OK;
    float value = this->reg_ == TEMPERATURE_REG ? 27.5f : this->reg_ == CO2_REG ? 600.0f : 1013.25f;
    uint32_t raw;
    memcpy(&raw, &value, sizeof(raw));
    out[0] = 0x03;
    out[1] = 0x04;
    put_be16(out + 2, raw & 0xFFFF);
    put_be16(out + 4, raw >> 16);
    uint8_t addr = ADDRESS;
    put_le16(out + 6, crc16(out, 6, crc16(&addr, 1)));
    if (this->reg_ == this->corrupt_reg)
      out[7] ^= 0x01;
    return i2c::ERROR_OK;
  }

  uint16_t corrupt_reg{0};

 protected:
  uint16_t reg_{0};
};

class EE895CrcTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->ee895_.set_i2c_bus(&this->bus_);
    this->ee895_.set_i2c_address(ADDRESS);
    this->ee895_.set_temperature_sensor(&this->temperature_);
    this->ee895_.set_co2_sensor(&this->co2_);
    this->ee895_.set_pressure_sensor(&this->pressure_);
  }

  // update() sends the temperature request and reads all three values 50 ms later.
  void measure_() {
    this->temperature_.state = NAN;
    this->co2_.state = NAN;
    this->pressure_.state = NAN;
    this->ee895_.update();
    delay(60);  // NOLINT
    App.scheduler.call(millis());
  }

  FakeBus bus_;
  EE895Component ee895_;
  sensor::Sensor temperature_;
  sensor::Sensor co2_;
  sensor::Sensor pressure_;
};

}  // namespace

TEST_F(EE895CrcTest, ValidFramesArePublished) {
  this->measure_();
  EXPECT_FLOAT_EQ(this->temperature_.state, 27.5f);
  EXPECT_FLOAT_EQ(this->co2_.state, 600.0f);
  EXPECT_FLOAT_EQ(this->pressure_.state, 1013.25f);
  EXPECT_FALSE(this->ee895_.status_has_warning());
}

// A frame that fails the Modbus CRC must not be published as 0, and the warning must stay set.
TEST_F(EE895CrcTest, CorruptFrameIsNotPublished) {
  this->bus_.corrupt_reg = CO2_REG;
  this->measure_();
  EXPECT_FLOAT_EQ(this->temperature_.state, 27.5f);
  EXPECT_TRUE(std::isnan(this->co2_.state));
  EXPECT_FLOAT_EQ(this->pressure_.state, 1013.25f);
  EXPECT_TRUE(this->ee895_.status_has_warning());
}

TEST_F(EE895CrcTest, WarningClearsOnceFramesAreValidAgain) {
  this->bus_.corrupt_reg = TEMPERATURE_REG;
  this->measure_();
  EXPECT_TRUE(std::isnan(this->temperature_.state));
  EXPECT_TRUE(this->ee895_.status_has_warning());
  this->bus_.corrupt_reg = 0;
  this->measure_();
  EXPECT_FLOAT_EQ(this->temperature_.state, 27.5f);
  EXPECT_FALSE(this->ee895_.status_has_warning());
}

}  // namespace esphome::ee895::testing
