#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <iterator>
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

// Sets App.get_loop_component_start_time(); the guard leaves it set when it goes out of scope.
static void set_loop_time(uint32_t now) { LoopBlockingGuard clock(nullptr, LOG_STR("test"), now); }

template<typename F> class Driven : public F {
 public:
  using F::F;
  static void run_all(Component *const *first, Component *const *last, uint32_t now) {
    PollingComponent::run_due_polls(first, last, now);
  }
  void run(uint32_t now) {
    Component *list[] = {this};
    run_all(list, list + 1, now);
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

class SensorTimeoutFilter : public ::testing::Test {
 protected:
  void SetUp() override { this->sensor_.add_filter(&this->filter_); }
  Sensor sensor_;
  Driven<TimeoutFilterLast> filter_{1000};
};

TEST_F(SensorTimeoutFilter, NotArmedAtBoot) {
  Capture out(this->sensor_);
  this->filter_.call_setup();
  EXPECT_FALSE(this->filter_.armed());
  this->filter_.run(millis() + 10000);
  EXPECT_EQ(out.count, 0);
}

// stop_poller() must run before output(), so a value published from the expiry output re-arms the filter
TEST_F(SensorTimeoutFilter, ValuePublishedDuringExpiryRearms) {
  bool republished = false;
  this->sensor_.add_on_state_callback([this, &republished](float) {
    if (!republished && !this->filter_.armed()) {
      republished = true;
      delay(2);
      this->sensor_.publish_state(9.0f);
    }
  });
  this->sensor_.publish_state(1.0f);
  const uint32_t first = this->filter_.deadline();
  this->filter_.run(first);
  EXPECT_TRUE(republished);
  EXPECT_TRUE(this->filter_.armed());
  EXPECT_GT(static_cast<int32_t>(this->filter_.deadline() - first), 0);
}

TEST_F(SensorTimeoutFilter, ArmsAtNowPlusPeriodOnEachValue) {
  const uint32_t before = millis();
  this->sensor_.publish_state(1.0f);
  const uint32_t after = millis();
  ASSERT_TRUE(this->filter_.armed());
  EXPECT_GE(this->filter_.deadline() - before, 1000u);
  EXPECT_LE(this->filter_.deadline() - before, after - before + 1000u);
  // A later value moves the deadline, so the old one no longer fires
  const uint32_t first = this->filter_.deadline();
  delay(2);
  this->sensor_.publish_state(2.0f);
  EXPECT_GT(static_cast<int32_t>(this->filter_.deadline() - first), 0);
  Capture out(this->sensor_);
  this->filter_.run(first);
  EXPECT_EQ(out.count, 0);
  EXPECT_TRUE(this->filter_.armed());
}

TEST_F(SensorTimeoutFilter, LastPassesTheValueAndOutputsItOnceOnExpiry) {
  Capture out(this->sensor_);
  this->sensor_.publish_state(7.0f);
  EXPECT_EQ(out.count, 1);
  const uint32_t deadline = this->filter_.deadline();
  this->filter_.run(deadline - 1);
  EXPECT_EQ(out.count, 1);
  this->filter_.run(deadline);
  EXPECT_EQ(out.count, 2);
  EXPECT_FLOAT_EQ(out.last, 7.0f);
  EXPECT_FALSE(this->filter_.armed());
  this->filter_.run(deadline + 5000);
  EXPECT_EQ(out.count, 2);
}

TEST(SensorTimeoutFilterConfigured, OutputsTheConfiguredValue) {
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

class SensorTimeoutThrottleFilter : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sensor_.add_filter(&this->filter_);
    set_loop_time(this->start_);
    this->sensor_.publish_state(1.0f);
  }
  Sensor sensor_;
  Driven<TimeoutThrottleFilter> filter_{1000};
  uint32_t start_{millis()};
  Capture out_{this->sensor_};
};

TEST_F(SensorTimeoutThrottleFilter, ThrottlesFiniteValues) {
  EXPECT_EQ(this->out_.count, 1);
  set_loop_time(this->start_ + 500);
  this->sensor_.publish_state(2.0f);
  EXPECT_EQ(this->out_.count, 1);
  set_loop_time(this->start_ + 1000);
  this->sensor_.publish_state(3.0f);
  EXPECT_EQ(this->out_.count, 2);
  EXPECT_FLOAT_EQ(this->out_.last, 3.0f);
}

TEST_F(SensorTimeoutThrottleFilter, NanBypassesTheThrottle) {
  set_loop_time(this->start_ + 100);
  this->sensor_.publish_state(NAN);
  EXPECT_EQ(this->out_.count, 2);
  EXPECT_TRUE(std::isnan(this->out_.last));
}

TEST_F(SensorTimeoutThrottleFilter, SuppressedInputStillRearms) {
  const uint32_t first = this->filter_.deadline();
  delay(2);
  set_loop_time(this->start_ + 500);
  this->sensor_.publish_state(2.0f);
  EXPECT_EQ(this->out_.count, 1);
  EXPECT_GT(static_cast<int32_t>(this->filter_.deadline() - first), 0);
  this->filter_.run(first);
  EXPECT_EQ(this->out_.count, 1);
  EXPECT_TRUE(this->filter_.armed());
}

TEST_F(SensorTimeoutThrottleFilter, ExpiryOutputsTheLastInputOnce) {
  set_loop_time(this->start_ + 500);
  this->sensor_.publish_state(2.0f);
  const uint32_t deadline = this->filter_.deadline();
  this->filter_.run(deadline);
  EXPECT_EQ(this->out_.count, 2);
  EXPECT_FLOAT_EQ(this->out_.last, 2.0f);
  EXPECT_FALSE(this->filter_.armed());
  this->filter_.run(deadline + 5000);
  EXPECT_EQ(this->out_.count, 2);
}

// A polled sensor like template: its filters are registered before it
class PolledSensor : public Sensor, public PollingComponent {
 public:
  explicit PolledSensor(uint32_t interval) : PollingComponent(interval) {}
  void update() override { this->publish_state(++this->reading); }
  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void arm_at(uint32_t deadline) { this->arm_poller_(deadline); }
  float reading{0};
};

template<typename F, typename... Args> void expect_fresh_reading_on_coincident_deadline(Args... args) {
  // Update interval == timeout
  PolledSensor sensor(20);
  Driven<F> filter(20, args...);
  sensor.add_filter(&filter);
  set_loop_time(millis());
  sensor.update();
  // Registration order, stably sorted by setup priority as Application::setup() does
  Component *list[] = {&filter, &sensor};
  std::stable_sort(std::begin(list), std::end(list), [](Component *a, Component *b) {
    return a->get_actual_setup_priority() > b->get_actual_setup_priority();
  });
  const uint32_t due = filter.deadline();
  sensor.arm_at(due);
  delay(25);
  Capture out(sensor);
  filter.run_all(list, std::end(list), due);
  EXPECT_EQ(out.count, 1);
  EXPECT_FLOAT_EQ(out.last, 2.0f);
  EXPECT_TRUE(filter.armed());
}

TEST(SensorTimeoutFilterOrder, ProducerRunsBeforeACoincidentTimeout) {
  expect_fresh_reading_on_coincident_deadline<TimeoutFilterLast>();
  expect_fresh_reading_on_coincident_deadline<TimeoutFilterConfigured>(configured_value);
  expect_fresh_reading_on_coincident_deadline<TimeoutThrottleFilter>();
}

}  // namespace esphome::sensor::testing
