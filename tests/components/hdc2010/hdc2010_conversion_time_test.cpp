#include <gtest/gtest.h>

#include "esphome/components/hdc2010/hdc2010.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::hdc2010::testing {
namespace {

constexpr uint8_t ADDRESS = 0x40;
constexpr uint8_t REG_TEMPERATURE_LOW = 0x00;
constexpr uint8_t REG_MEASUREMENT_CONF = 0x0F;
constexpr uint8_t MEAS_TRIG = 0x01;
// HDC2010 datasheet (SNAS693D), 6.5: 14-bit conversion times, temperature 610 us + humidity 660 us
constexpr uint32_t CONVERSION_TIME_US = 610 + 660;

// Records when the measurement is triggered and when the result is first read.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0) {
      if (size == 2 && data[0] == REG_MEASUREMENT_CONF && (data[1] & MEAS_TRIG))
        this->trigger_us = micros();
      return i2c::ERROR_OK;
    }
    if (size == 1 && data[0] == REG_TEMPERATURE_LOW && this->read_us == 0)
      this->read_us = micros();
    for (size_t i = 0; i < out_size; i++)
      out[i] = 0;
    return i2c::ERROR_OK;
  }

  uint32_t trigger_us{0};
  uint32_t read_us{0};
};

}  // namespace

// The result must not be read before the conversion started by update() has finished, or the
// previous sample (0x0000, -40 C and 0 %RH after power-up) is published.
TEST(HDC2010ConversionTimeTest, ReadsAfterTheConversionTime) {
  FakeBus bus;
  HDC2010Component hdc;
  sensor::Sensor temperature;
  hdc.set_i2c_bus(&bus);
  hdc.set_i2c_address(ADDRESS);
  hdc.set_temperature_sensor(&temperature);

  hdc.update();
  ASSERT_NE(bus.trigger_us, 0u);
  const uint32_t start = millis();
  while (!temperature.has_state() && millis() - start < 100)
    App.scheduler.call(millis());
  ASSERT_TRUE(temperature.has_state());
  EXPECT_GE(bus.read_us - bus.trigger_us, CONVERSION_TIME_US);
}

}  // namespace esphome::hdc2010::testing
