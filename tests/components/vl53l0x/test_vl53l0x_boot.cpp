#include <gtest/gtest.h>

#include <array>

#include "esphome/components/vl53l0x/vl53l0x_sensor.h"
#include "esphome/core/hal.h"

namespace esphome::vl53l0x::testing {

// Datasheet DS11555 section 3.9: "tBOOT is 1.2 ms maximum."
static constexpr uint32_t DATASHEET_BOOT_TIME_US = 1200;

// Notes when the enable (XSHUT) pin goes high
class EnablePin final : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override {
    if (value && !this->level)
      this->raised_at = micros();
    this->level = value;
  }
  size_t dump_summary(char *buffer, size_t len) const override { return 0; }

  bool level{false};
  uint32_t raised_at{0};
};

// Registers that read as zero; notes when the first transfer starts
class FirstTransferBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (!this->used) {
      this->used = true;
      this->first_at = micros();
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = 0;
    return i2c::ERROR_OK;
  }

  bool used{false};
  uint32_t first_at{0};
};

class VL53L0XBootTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Sensors of other tests are gone, so only this one may be in the shared list
    VL53L0XSensor::vl53_sensors.clear();
    VL53L0XSensor::vl53_sensors.push_back(&this->sensor_);
    VL53L0XSensor::enable_pin_setup_complete = false;
    this->sensor_.set_i2c_bus(&this->bus_);
    this->sensor_.set_i2c_address(0x29);
    this->sensor_.set_enable_pin(&this->pin_);
    this->sensor_.set_signal_rate_limit(0.25f);
    this->sensor_.set_long_range(false);
    // The bus never reports the SPAD info as ready, so setup stops at this timeout
    this->sensor_.set_timeout_us(1000);
  }
  void TearDown() override {
    VL53L0XSensor::vl53_sensors.clear();
    VL53L0XSensor::enable_pin_setup_complete = false;
  }

  EnablePin pin_;
  FirstTransferBus bus_;
  VL53L0XSensor sensor_;
};

TEST_F(VL53L0XBootTest, WaitsForFirmwareBootAfterEnable) {
  this->sensor_.setup();
  ASSERT_TRUE(this->pin_.level);
  ASSERT_TRUE(this->bus_.used);
  EXPECT_GE(this->bus_.first_at - this->pin_.raised_at, DATASHEET_BOOT_TIME_US)
      << "the first I2C transfer must wait out the maximum firmware boot time";
}

}  // namespace esphome::vl53l0x::testing
