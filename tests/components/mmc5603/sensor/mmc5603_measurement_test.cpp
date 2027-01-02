#include <gtest/gtest.h>

#include "esphome/components/mmc5603/mmc5603.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "../measuring_bus.h"

namespace esphome::mmc5603::testing {

namespace {

class MMC5603MeasurementTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_i2c_bus(&this->bus_);
    this->sut_.set_i2c_address(ADDRESS);
    this->sut_.set_field_strength_x_sensor(&this->x_);
    this->sut_.set_field_strength_y_sensor(&this->y_);
    this->sut_.set_field_strength_z_sensor(&this->z_);
    // 0.00625 uT per LSB, zero field at 2^19; the low four bits are left 0.
    this->bus_.set_result((1 << 19) + 1600, (1 << 19) - 3200, (1 << 19) + 4800);
  }

  void TearDown() override { App.scheduler.cancel_timeout(&this->sut_, uint32_t{0}); }

  void run_scheduler_() {
    delay(30);  // NOLINT
    App.scheduler.call(millis());
  }

  MeasuringBus bus_;
  MMC5603Component sut_;
  sensor::Sensor x_;
  sensor::Sensor y_;
  sensor::Sensor z_;
};

TEST_F(MMC5603MeasurementTest, ReadsTheDataAfterTheMeasurementIsDone) {
  this->sut_.update();
  EXPECT_FALSE(this->x_.has_state());

  this->run_scheduler_();
  ASSERT_TRUE(this->x_.has_state());
  EXPECT_FLOAT_EQ(this->x_.state, 10.0f);
  EXPECT_FLOAT_EQ(this->y_.state, -20.0f);
  EXPECT_FLOAT_EQ(this->z_.state, 30.0f);
  EXPECT_FALSE(this->sut_.status_has_warning());
}

TEST_F(MMC5603MeasurementTest, NothingIsPublishedWhenTheMeasurementIsNotDone) {
  this->bus_.completes = false;
  this->sut_.update();
  this->run_scheduler_();
  EXPECT_FALSE(this->x_.has_state());
  EXPECT_FALSE(this->y_.has_state());
  EXPECT_FALSE(this->z_.has_state());
  EXPECT_TRUE(this->sut_.status_has_warning());
}

TEST_F(MMC5603MeasurementTest, UpdateWhileTheReadIsPendingDoesNotRestartTheMeasurement) {
  // An update_interval shorter than the measurement time polls again before the read
  this->sut_.update();
  this->sut_.update();
  EXPECT_EQ(this->bus_.measurements_started, 1u);

  this->run_scheduler_();
  ASSERT_TRUE(this->x_.has_state());
  EXPECT_FLOAT_EQ(this->x_.state, 10.0f);
  EXPECT_FALSE(this->sut_.status_has_warning());

  // Once the read has run, the next update starts a new measurement
  this->sut_.update();
  EXPECT_EQ(this->bus_.measurements_started, 2u);
  this->run_scheduler_();
}

}  // namespace

}  // namespace esphome::mmc5603::testing
