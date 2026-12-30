#include <gtest/gtest.h>

#include "esphome/components/bmi160/bmi160.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::bmi160::testing {

// Models the BMI160 register file: reads auto-increment from the register written first.
class FakeBus : public i2c::I2CBus {
 public:
  static constexpr uint8_t ADDRESS = 0x68;

  FakeBus() { this->regs[0x00] = 0xD1; }  // CHIP_ID

  void set_temperature(int16_t raw) {
    this->regs[0x20] = static_cast<uint16_t>(raw) & 0xFF;
    this->regs[0x21] = static_cast<uint16_t>(raw) >> 8;
  }

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(address, ADDRESS);
    if (write_count == 0)
      return i2c::ERROR_OK;
    uint8_t reg = write_buffer[0];
    for (size_t i = 1; i < write_count; i++)
      this->regs[(reg + i - 1) & 0x7F] = write_buffer[i];
    for (size_t i = 0; i < read_count; i++)
      read_buffer[i] = this->regs[(reg + i) & 0x7F];
    return i2c::ERROR_OK;
  }

  uint8_t regs[0x80]{};
};

class BMI160TemperatureTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->component_.set_i2c_bus(&this->bus_);
    this->component_.set_i2c_address(FakeBus::ADDRESS);
    this->component_.set_temperature_sensor(&this->temperature_);
    this->component_.setup();
    // setup() waits for the accelerometer and then the gyroscope to wake up before configuring them
    for (int i = 0; i < 3; i++) {
      delay(60);  // NOLINT
      App.scheduler.call(millis());
    }
    ASSERT_FALSE(this->component_.is_failed());
  }

  float read_temperature_(int16_t raw) {
    this->bus_.set_temperature(raw);
    this->component_.update();
    return this->temperature_.state;
  }

  FakeBus bus_;
  sensor::Sensor temperature_;
  BMI160Component component_;
};

// BST-BMI160-DS000-09, section 2.11.8: the resolution is 1/2^9 K/LSB around 23 °C,
// with 0x7FFF at 87 - 1/2^9 °C and 0x8001 at -41 + 1/2^9 °C.
TEST_F(BMI160TemperatureTest, ScalesByTheDatasheetResolution) {
  EXPECT_FLOAT_EQ(this->read_temperature_(0x0000), 23.0f);
  EXPECT_FLOAT_EQ(this->read_temperature_(512), 24.0f);
  EXPECT_FLOAT_EQ(this->read_temperature_(-512), 22.0f);
  EXPECT_FLOAT_EQ(this->read_temperature_(3584), 30.0f);
  EXPECT_FLOAT_EQ(this->read_temperature_(0x7FFF), 87.0f - 1.0f / 512);
  EXPECT_FLOAT_EQ(this->read_temperature_(-0x7FFF), -41.0f + 1.0f / 512);
}

}  // namespace esphome::bmi160::testing
