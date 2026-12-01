#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <thread>

#include "esphome/components/integration/integration_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/hal.h"

namespace esphome::integration::testing {

// The integration sensor reads the real millis(), so the tests sleep between readings.
static void wait_ms(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

class IntegrationSensorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->integration_.set_source_sensor(&this->source_);
    this->integration_.set_time(INTEGRATION_SENSOR_TIME_MILLISECOND);
    this->integration_.set_method(INTEGRATION_METHOD_TRAPEZOID);
    this->integration_.set_restore(false);
    this->integration_.setup();
  }

  sensor::Sensor source_;
  IntegrationSensor integration_;
};

// The first reading after boot only starts the time base: the time since setup adds nothing,
// instead of being integrated as if the source had read 0 at setup.
TEST_F(IntegrationSensorTest, FirstReadingOnlyStartsTheTimeBase) {
  wait_ms(100);
  this->source_.publish_state(1.0f);  // without the fix: ~100 ms * (0 + 1) / 2 = ~50
  EXPECT_EQ(this->integration_.state, 0.0f);
}

// A NaN reading drops the time base: the first valid reading after the gap only restarts it,
// so the gap adds nothing, and integration carries on from there.
TEST_F(IntegrationSensorTest, NaNGapAddsNothing) {
  this->source_.publish_state(0.0f);
  this->source_.publish_state(NAN);
  wait_ms(100);
  const uint32_t restart = millis();
  this->source_.publish_state(1.0f);  // without the reset: ~100 ms * (0 + 1) / 2 = ~50
  EXPECT_EQ(this->integration_.state, 0.0f);

  wait_ms(20);
  this->source_.publish_state(1.0f);  // (1 + 1) / 2 over the time since the restart
  EXPECT_GT(this->integration_.state, 0.0f);
  // A time base that wasn't restarted would also count the 100 ms gap.
  EXPECT_LE(this->integration_.state, millis() - restart);
}

}  // namespace esphome::integration::testing
