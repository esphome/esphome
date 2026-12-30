#include <gtest/gtest.h>

#include "esphome/components/hdc2080/hdc2080.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::hdc2080::testing {
namespace {

constexpr uint8_t ADDRESS = 0x40;
constexpr uint8_t REG_MEASUREMENT_CONFIGURATION = 0x0F;

// Records the last byte written to the measurement configuration register and returns
// 25.5 C (0x6666) and 50 %RH (0x8000) from the data registers.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (out_size == 0) {
      if (size == 2 && data[0] == REG_MEASUREMENT_CONFIGURATION)
        this->meas_conf = data[1];
      return i2c::ERROR_OK;
    }
    for (size_t i = 0; i < out_size; i++) {
      size_t reg = data[0] + i;
      out[i] = reg < sizeof(this->regs) ? this->regs[reg] : 0;
    }
    return i2c::ERROR_OK;
  }

  int meas_conf{-1};
  uint8_t regs[4]{0x66, 0x66, 0x00, 0x80};
};

class HDC2080MeasConfTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->hdc_.set_i2c_bus(&this->bus_);
    this->hdc_.set_i2c_address(ADDRESS);
  }

  // update() reads the result from a 5 ms timeout; run the scheduler past it.
  void run_update_() {
    this->hdc_.update();
    delay(10);  // NOLINT
    App.scheduler.call(millis());
  }

  FakeBus bus_;
  HDC2080Component hdc_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
};

}  // namespace

TEST_F(HDC2080MeasConfTest, BothSensorsMeasureHumidityAndTemperature) {
  this->hdc_.set_temperature_sensor(&this->temperature_);
  this->hdc_.set_humidity_sensor(&this->humidity_);
  this->run_update_();
  EXPECT_EQ(this->bus_.meas_conf, 0x01);  // MEAS_CONF 00, MEAS_TRIG
  EXPECT_NEAR(this->temperature_.state, 25.5f, 0.01f);
  EXPECT_NEAR(this->humidity_.state, 50.0f, 0.01f);
}

TEST_F(HDC2080MeasConfTest, TemperatureOnlyMeasuresTemperature) {
  this->hdc_.set_temperature_sensor(&this->temperature_);
  this->run_update_();
  EXPECT_EQ(this->bus_.meas_conf, 0x03);  // MEAS_CONF 01, MEAS_TRIG
  EXPECT_NEAR(this->temperature_.state, 25.5f, 0.01f);
}

// MEAS_CONF 10 is "NA" in the datasheet (Table 8-38), so humidity alone has to be measured
// with the humidity + temperature setting.
TEST_F(HDC2080MeasConfTest, HumidityOnlyUsesHumidityAndTemperatureSetting) {
  this->hdc_.set_humidity_sensor(&this->humidity_);
  this->run_update_();
  EXPECT_EQ(this->bus_.meas_conf & 0x06, 0x00);
  EXPECT_EQ(this->bus_.meas_conf, 0x01);
  EXPECT_NEAR(this->humidity_.state, 50.0f, 0.01f);
}

}  // namespace esphome::hdc2080::testing
