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

// A NaN reading drops the time base: the first valid reading after the gap only restarts it,
// so the gap adds nothing, and integration carries on from there.
TEST(IntegrationSensor, NaNGapAddsNothing) {
  sensor::Sensor source;
  IntegrationSensor integration;
  integration.set_source_sensor(&source);
  integration.set_time(INTEGRATION_SENSOR_TIME_MILLISECOND);
  integration.set_method(INTEGRATION_METHOD_TRAPEZOID);
  integration.set_restore(false);
  integration.setup();

  source.publish_state(0.0f);
  source.publish_state(NAN);
  wait_ms(100);
  const uint32_t restart = millis();
  source.publish_state(1.0f);  // without the reset: ~100 ms * (0 + 1) / 2 = ~50
  EXPECT_EQ(integration.state, 0.0f);

  wait_ms(20);
  source.publish_state(1.0f);  // (1 + 1) / 2 over the time since the restart
  EXPECT_GT(integration.state, 0.0f);
  // A time base that wasn't restarted would also count the 100 ms gap.
  EXPECT_LE(integration.state, millis() - restart);
}

}  // namespace esphome::integration::testing
