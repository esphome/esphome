#include <gtest/gtest.h>

#include "esphome/components/hdc302x/hdc302x.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::hdc302x::testing {
namespace {

constexpr uint8_t ADDRESS = 0x44;

// Like the chip, NACKs a read that comes before the measurement has had its maximum duration
// (SNAS778D, 6.5 tmeas max: 14.1, 8.4, 5.7 and 4.2 ms), then answers 25 °C and 50 %RH.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size == 2 && data[0] == 0x24) {
      this->triggered_us_ = micros();
      this->max_us_ = max_measurement_us(data[1]);
      return i2c::ERROR_OK;
    }
    if (out_size == 0)
      return i2c::ERROR_OK;
    this->reads++;
    if (micros() - this->triggered_us_ < this->max_us_)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    const uint8_t words[2][2] = {{0x66, 0x66}, {0x80, 0x00}};
    for (size_t i = 0; i + 3 <= out_size; i += 3) {
      out[i] = words[i / 3][0];
      out[i + 1] = words[i / 3][1];
      out[i + 2] = crc8(words[i / 3], 2, 0xFF, 0x31, true);
    }
    return i2c::ERROR_OK;
  }

  static uint32_t max_measurement_us(uint8_t mode) {
    switch (mode) {
      case 0x0B:
        return 8400;
      case 0x16:
        return 5700;
      case 0xFF:
        return 4200;
      default:
        return 14100;
    }
  }

  int reads{0};

 protected:
  uint32_t triggered_us_{0};
  uint32_t max_us_{0};
};

class HDC302XMeasurementTimeTest : public ::testing::TestWithParam<HDC302XPowerMode> {
 protected:
  void SetUp() override {
    this->sensor_.set_i2c_bus(&this->bus_);
    this->sensor_.set_i2c_address(ADDRESS);
    this->sensor_.set_temperature_sensor(&this->temperature_);
    this->sensor_.set_humidity_sensor(&this->humidity_);
    this->sensor_.set_power_mode(GetParam());
  }

  FakeBus bus_;
  HDC302XComponent sensor_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
};

}  // namespace

// update() must not read the result before the datasheet's maximum measurement duration.
TEST_P(HDC302XMeasurementTimeTest, ReadsAfterTheMaximumMeasurementDuration) {
  {
    // set_timeout() counts from the loop clock, so start it now as the main loop would.
    LoopBlockingGuard clock(nullptr, LOG_STR("test"), millis());
    this->sensor_.update();
  }
  const uint32_t start = millis();
  while (this->bus_.reads == 0 && millis() - start < 100)
    App.scheduler.call(millis());
  ASSERT_EQ(this->bus_.reads, 1);
  EXPECT_NEAR(this->temperature_.state, 25.0f, 0.01f);
  EXPECT_NEAR(this->humidity_.state, 50.0f, 0.01f);
}

INSTANTIATE_TEST_SUITE_P(PowerModes, HDC302XMeasurementTimeTest,
                         ::testing::Values(HDC302XPowerMode::HIGH_ACCURACY, HDC302XPowerMode::BALANCED,
                                           HDC302XPowerMode::LOW_POWER, HDC302XPowerMode::ULTRA_LOW_POWER));

}  // namespace esphome::hdc302x::testing
