#include "esphome/components/m5stack_8encoder/m5stack_8encoder.h"
#include <gtest/gtest.h>

namespace esphome::m5stack_8encoder::testing {

TEST(M5Stack8EncoderSensorTest, BoundsAndImmediateReverse) {
  M5Stack8EncoderSensor sensor;
  sensor.set_min_value(0);
  sensor.set_max_value(100);
  sensor.set_initial_value(50);
  sensor.set_publish_initial_value(true);
  sensor.process_count(1000);
  EXPECT_FLOAT_EQ(sensor.state, 50);
  sensor.process_count(2000);
  EXPECT_FLOAT_EQ(sensor.state, 100);
  sensor.process_count(1999);
  EXPECT_FLOAT_EQ(sensor.state, 99);
  sensor.process_count(1000);
  EXPECT_FLOAT_EQ(sensor.state, 0);
  sensor.process_count(1001);
  EXPECT_FLOAT_EQ(sensor.state, 1);
}

TEST(M5Stack8EncoderSensorTest, RolloverAndRecovery) {
  M5Stack8EncoderSensor sensor;
  sensor.process_count(0xFFFFFFFF);
  EXPECT_FALSE(sensor.has_state());
  sensor.process_count(0);
  EXPECT_FLOAT_EQ(sensor.state, 1);
  sensor.process_count(0xFFFFFFFF);
  EXPECT_FLOAT_EQ(sensor.state, 0);
  sensor.reset_baseline();
  sensor.process_count(0);
  EXPECT_FLOAT_EQ(sensor.state, 0);
  sensor.process_count(1);
  EXPECT_FLOAT_EQ(sensor.state, 1);
}

}  // namespace esphome::m5stack_8encoder::testing
