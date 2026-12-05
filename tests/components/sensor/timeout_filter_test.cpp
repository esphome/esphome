#include <gtest/gtest.h>

#include <type_traits>

#include "esphome/components/sensor/filter.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::sensor::testing {

static_assert(!HasLoopOverride<TimeoutFilterLast>::value);
static_assert(!HasLoopOverride<TimeoutFilterConfigured>::value);
static_assert(!HasLoopOverride<TimeoutThrottleFilter>::value);

static float configured_value() { return 42.0f; }

template<typename F> class Driven : public F {
 public:
  using F::F;
  void run(uint32_t now) {
    Component *list[] = {this};
    PollingComponent::run_due_polls(list, list + 1, now);
  }
  uint32_t deadline() const { return this->next_update_; }
  bool armed() const { return this->is_poller_armed_(); }
};

struct Capture {
  explicit Capture(Sensor &sensor) {
    sensor.add_on_state_callback([this](float value) {
      this->count++;
      this->last = value;
    });
  }
  int count{0};
  float last{NAN};
};

TEST(SensorTimeoutFilter, NotArmedAtBoot) {
  Sensor sensor;
  Driven<TimeoutFilterLast> filter(1000);
  sensor.add_filter(&filter);
  Capture out(sensor);
  filter.call_setup();
  EXPECT_FALSE(filter.armed());
  filter.run(millis() + 10000);
  EXPECT_EQ(out.count, 0);
}

TEST(SensorTimeoutFilter, ArmsAtNowPlusPeriodOnEachValue) {
  Sensor sensor;
  Driven<TimeoutFilterLast> filter(1000);
  sensor.add_filter(&filter);
  const uint32_t before = millis();
  sensor.publish_state(1.0f);
  const uint32_t after = millis();
  ASSERT_TRUE(filter.armed());
  EXPECT_GE(filter.deadline() - before, 1000u);
  EXPECT_LE(filter.deadline() - before, after - before + 1000u);
  // A later value moves the deadline, so the old one no longer fires
  const uint32_t first = filter.deadline();
  delay(2);
  sensor.publish_state(2.0f);
  EXPECT_GT(static_cast<int32_t>(filter.deadline() - first), 0);
  Capture out(sensor);
  filter.run(first);
  EXPECT_EQ(out.count, 0);
  EXPECT_TRUE(filter.armed());
}

TEST(SensorTimeoutFilter, LastOutputsOnceOnExpiry) {
  Sensor sensor;
  Driven<TimeoutFilterLast> filter(1000);
  sensor.add_filter(&filter);
  sensor.publish_state(7.0f);
  Capture out(sensor);
  const uint32_t deadline = filter.deadline();
  filter.run(deadline - 1);
  EXPECT_EQ(out.count, 0);
  filter.run(deadline);
  EXPECT_EQ(out.count, 1);
  EXPECT_FLOAT_EQ(out.last, 7.0f);
  EXPECT_FALSE(filter.armed());
  filter.run(deadline + 5000);
  EXPECT_EQ(out.count, 1);
}

TEST(SensorTimeoutFilter, LastPassesNan) {
  Sensor sensor;
  Driven<TimeoutFilterLast> filter(1000);
  sensor.add_filter(&filter);
  Capture out(sensor);
  sensor.publish_state(NAN);
  EXPECT_EQ(out.count, 1);
  filter.run(filter.deadline());
  EXPECT_EQ(out.count, 2);
  EXPECT_TRUE(std::isnan(out.last));
}

TEST(SensorTimeoutFilter, ConfiguredOutputsTheConfiguredValue) {
  Sensor sensor;
  Driven<TimeoutFilterConfigured> filter(500, configured_value);
  sensor.add_filter(&filter);
  sensor.publish_state(3.0f);
  Capture out(sensor);
  filter.run(filter.deadline());
  EXPECT_EQ(out.count, 1);
  EXPECT_FLOAT_EQ(out.last, 42.0f);
  EXPECT_FALSE(filter.armed());
}

}  // namespace esphome::sensor::testing
