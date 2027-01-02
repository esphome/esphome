#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "esphome/components/sensor/filter.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::sensor::testing {

static constexpr uint32_t PERIOD_MS = 1000;
static constexpr uint32_t STEP_MS = 10;

static optional<float> double_value(float value) { return value * 2.0f; }

/// A sensor with the filter followed by another one, which links the filter a second time
template<typename T> struct TimerFixture {
  Sensor sensor;
  T filter;
  ApplyFilter<double_value> next;
  std::vector<float> seen;

  template<typename... Args> explicit TimerFixture(Args... args) : filter(args...) {
    this->sensor.add_filter(&this->filter);
    this->sensor.add_filter(&this->next);
    this->sensor.add_on_state_callback([this](float state) { this->seen.push_back(state); });
    // The first run of an interval comes after a random part of the period
    this->run_for(PERIOD_MS);
    this->seen.clear();
  }
  ~TimerFixture() { App.scheduler.cancel_interval(&this->filter); }

  void run_for(uint32_t ms) {
    for (uint32_t done = 0; done < ms; done += STEP_MS) {
      delay(STEP_MS);
      App.scheduler.call(millis());
    }
  }
};

TEST(SensorThrottleAverageFilter, SendsOneAveragePerPeriodThroughTheChain) {
  TimerFixture<ThrottleAverageFilter> f(PERIOD_MS);
  f.sensor.publish_state(1.0f);
  f.sensor.publish_state(NAN);
  f.sensor.publish_state(3.0f);
  f.run_for(PERIOD_MS);
  f.run_for(PERIOD_MS);  // no values in this one
  EXPECT_EQ(f.seen, (std::vector<float>{4.0f}));
}

TEST(SensorHeartbeatFilter, RepeatsTheLastValueEveryPeriod) {
  TimerFixture<HeartbeatFilter> f(PERIOD_MS, false);
  f.run_for(PERIOD_MS);
  EXPECT_TRUE(f.seen.empty());
  f.sensor.publish_state(3.0f);
  EXPECT_TRUE(f.seen.empty());
  f.run_for(2 * PERIOD_MS);
  EXPECT_EQ(f.seen, (std::vector<float>{6.0f, 6.0f}));
}

TEST(SensorHeartbeatFilter, OptimisticAlsoSendsAtOnce) {
  TimerFixture<HeartbeatFilter> f(PERIOD_MS, true);
  f.sensor.publish_state(3.0f);
  EXPECT_EQ(f.seen, (std::vector<float>{6.0f}));
  f.run_for(PERIOD_MS);
  EXPECT_EQ(f.seen, (std::vector<float>{6.0f, 6.0f}));
}

template<typename T> void expect_linking_again_keeps_period(TimerFixture<T> &f) {
  f.sensor.publish_state(3.0f);
  while (f.seen.empty())
    f.run_for(STEP_MS);
  f.sensor.publish_state(3.0f);
  f.run_for(PERIOD_MS / 4);
  f.sensor.set_filters({&f.filter});
  // A restarted interval would run within the next half period
  f.run_for(PERIOD_MS * 11 / 20);
  EXPECT_EQ(f.seen, (std::vector<float>{6.0f}));
  f.run_for(PERIOD_MS * 2 / 5);
  EXPECT_EQ(f.seen, (std::vector<float>{6.0f, 3.0f}));
}

TEST(SensorThrottleAverageFilter, LinkingItAgainDoesNotRestartThePeriod) {
  TimerFixture<ThrottleAverageFilter> f(PERIOD_MS);
  expect_linking_again_keeps_period(f);
}

TEST(SensorHeartbeatFilter, LinkingItAgainDoesNotRestartThePeriod) {
  TimerFixture<HeartbeatFilter> f(PERIOD_MS, false);
  expect_linking_again_keeps_period(f);
}

}  // namespace esphome::sensor::testing
