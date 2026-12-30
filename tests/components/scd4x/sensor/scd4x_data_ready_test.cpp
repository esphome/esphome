#include <gtest/gtest.h>

#include "esphome/components/scd4x/scd4x.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "../sensirion_bus.h"

namespace esphome::scd4x::testing {

namespace {

class SCD4XDataReadyTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_i2c_bus(&this->bus_);
    this->sut_.set_i2c_address(ADDRESS);
    this->sut_.set_temperature_offset(0.0f);
    this->sut_.set_co2_sensor(&this->co2_);
    this->sut_.set_temperature_sensor(&this->temperature_);
    this->sut_.set_humidity_sensor(&this->humidity_);
    // setup() waits 1000 ms for the sensor to idle, then 500 ms after stopping measurements
    this->sut_.setup();
    this->run_scheduler_(1010);
    this->run_scheduler_(510);
    ASSERT_FALSE(this->sut_.is_failed());
  }

  void run_scheduler_(uint32_t ms) {
    delay(ms);  // NOLINT
    App.scheduler.call(millis());
  }

  SCD4XBus bus_;
  SCD4XComponent sut_;
  sensor::Sensor co2_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
};

TEST_F(SCD4XDataReadyTest, ReadsTheMeasurementWhenDataIsReady) {
  this->bus_.data_ready = true;
  this->sut_.update();
  this->run_scheduler_(5);

  EXPECT_EQ(this->bus_.read_measurement_commands, 1);
  ASSERT_TRUE(this->co2_.has_state());
  EXPECT_FLOAT_EQ(this->co2_.state, 800.0f);
  EXPECT_NEAR(this->temperature_.state, 20.0f, 0.01f);
  EXPECT_FLOAT_EQ(this->humidity_.state, 50.0f);
  EXPECT_FALSE(this->sut_.status_has_warning());
}

TEST_F(SCD4XDataReadyTest, Status0x8000MeansNotReady) {
  this->bus_.data_ready = false;
  this->sut_.update();
  this->run_scheduler_(5);

  // read_measurement would be NACKed, so it must not be sent
  EXPECT_EQ(this->bus_.read_measurement_commands, 0);
  EXPECT_FALSE(this->co2_.has_state());
  EXPECT_FALSE(this->temperature_.has_state());
  EXPECT_FALSE(this->humidity_.has_state());
  EXPECT_TRUE(this->sut_.status_has_warning());
}

}  // namespace

}  // namespace esphome::scd4x::testing
