#include <gtest/gtest.h>

#include <array>
#include <tuple>

#include "esphome/components/bmp280_base/bmp280_base.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::bmp280_base::testing {
namespace {

constexpr uint8_t REGISTER_CONTROL = 0xF4;
constexpr uint8_t REGISTER_PRESSUREDATA = 0xF7;
constexpr uint8_t REGISTER_TEMPDATA = 0xFA;

// The datasheet's worked example: adc_T=519888 gives 25.08 C, adc_P=415148 gives 1006.53 hPa.
constexpr BMP280CalibrationData DATASHEET_CALIBRATION{
    27504, 26435, -1000, 36477, -10685, 3024, 2855, 140, -7, 15500, -14600, 6000,
};

// Like the chip in forced mode, the data registers keep their old content (here the 0x80000 reset value) until the
// conversion is done. The conversion takes the maximum measurement time of BST-BMP280-DS001 Table 13.
class FakeBMP280 final : public BMP280Component {
 public:
  explicit FakeBMP280(uint32_t max_us) : max_us_(max_us) { this->calibration_ = DATASHEET_CALIBRATION; }

  int reads{0};

 protected:
  bool bmp_read_byte(uint8_t a_register, uint8_t *data) override { return false; }
  bool bmp_write_byte(uint8_t a_register, uint8_t data) override {
    if (a_register == REGISTER_CONTROL && (data & 0b11) == 0b01)
      this->triggered_us_ = micros();
    return true;
  }
  bool bmp_read_bytes(uint8_t a_register, uint8_t *data, size_t len) override {
    EXPECT_EQ(len, 3u);
    this->reads++;
    const bool done = micros() - this->triggered_us_ >= this->max_us_;
    const uint32_t raw = !done ? 0x80000 : a_register == REGISTER_TEMPDATA ? 519888 : 415148;
    EXPECT_TRUE(a_register == REGISTER_TEMPDATA || a_register == REGISTER_PRESSUREDATA);
    data[0] = raw >> 12;
    data[1] = raw >> 4;
    data[2] = raw << 4;
    return true;
  }
  bool bmp_read_byte_16_le(uint8_t a_register, uint16_t *data) override { return false; }

  uint32_t max_us_;
  uint32_t triggered_us_{0};
};

// Pressure oversampling, temperature oversampling, maximum measurement time from Table 13.
using Setting = std::tuple<BMP280Oversampling, BMP280Oversampling, uint32_t>;

class BMP280MeasurementTimeTest : public ::testing::TestWithParam<Setting> {};

}  // namespace

// update() must not read the result before the datasheet's maximum measurement time.
TEST_P(BMP280MeasurementTimeTest, ReadsAfterTheMaximumMeasurementTime) {
  const auto [pressure_oversampling, temperature_oversampling, max_us] = GetParam();
  FakeBMP280 sensor(max_us);
  sensor::Sensor temperature, pressure;
  sensor.set_temperature_sensor(&temperature);
  sensor.set_pressure_sensor(&pressure);
  sensor.set_pressure_oversampling(pressure_oversampling);
  sensor.set_temperature_oversampling(temperature_oversampling);
  {
    // set_timeout() counts from the loop clock, so start it now as the main loop would.
    LoopBlockingGuard clock(nullptr, LOG_STR("test"), millis());
    sensor.update();
  }
  const uint32_t start = millis();
  while (sensor.reads == 0 && millis() - start < 100)
    App.scheduler.call(millis());
  ASSERT_GT(sensor.reads, 0);
  EXPECT_NEAR(temperature.state, 25.08f, 0.01f);
  EXPECT_NEAR(pressure.state, 1006.53f, 0.01f);
}

INSTANTIATE_TEST_SUITE_P(
    Table13, BMP280MeasurementTimeTest,
    ::testing::Values(Setting{BMP280_OVERSAMPLING_1X, BMP280_OVERSAMPLING_1X, 6400},      // Ultra low power
                      Setting{BMP280_OVERSAMPLING_2X, BMP280_OVERSAMPLING_1X, 8700},      // Low power
                      Setting{BMP280_OVERSAMPLING_4X, BMP280_OVERSAMPLING_1X, 13300},     // Standard resolution
                      Setting{BMP280_OVERSAMPLING_8X, BMP280_OVERSAMPLING_1X, 22500},     // High resolution
                      Setting{BMP280_OVERSAMPLING_16X, BMP280_OVERSAMPLING_2X, 43200}));  // Ultra high resolution

}  // namespace esphome::bmp280_base::testing
