#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/sensor/filter.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

static optional<float> double_or_drop(float x) {
  if (x < 0.0f)
    return {};
  return x * 2.0f;
}

// The filter has no bytes beyond its base
static_assert(sizeof(ApplyFilter<double_or_drop>) == sizeof(Filter));

TEST(SensorApplyFilter, PublishesWhatTheFunctionReturns) {
  Sensor sensor;
  ApplyFilter<double_or_drop> filter;
  sensor.add_filter(&filter);
  std::vector<float> seen;
  sensor.add_on_state_callback([&seen](float state) { seen.push_back(state); });

  sensor.publish_state(1.5f);
  sensor.publish_state(-1.0f);
  sensor.publish_state(4.0f);

  EXPECT_EQ(seen, (std::vector<float>{3.0f, 8.0f}));
  EXPECT_EQ(sensor.get_raw_state(), 4.0f);
}

static optional<float> add_one(float x) { return x + 1.0f; }

// A constant chain is built at compile time and holds no per-sensor state
static constexpr ConstFilterChain DOUBLE_OR_DROP_CHAIN{double_or_drop};

static void record(Sensor &sensor, std::vector<float> &seen) {
  sensor.add_on_state_callback([&seen](float state) { seen.push_back(state); });
}

TEST(SensorConstFilterChain, SharedBySensors) {
  Sensor a;
  Sensor b;
  a.set_const_filter_chain(&DOUBLE_OR_DROP_CHAIN);
  b.set_const_filter_chain(&DOUBLE_OR_DROP_CHAIN);
  std::vector<float> seen_a;
  std::vector<float> seen_b;
  record(a, seen_a);
  record(b, seen_b);

  a.publish_state(1.5f);
  b.publish_state(-1.0f);
  b.publish_state(2.0f);
  a.publish_state(-3.0f);

  EXPECT_EQ(seen_a, (std::vector<float>{3.0f}));
  EXPECT_EQ(seen_b, (std::vector<float>{4.0f}));
  EXPECT_EQ(a.get_raw_state(), -3.0f);
}

TEST(SensorConstFilterChain, AddFilterAppendsWithoutChangingOtherSensors) {
  Sensor a;
  Sensor b;
  a.set_const_filter_chain(&DOUBLE_OR_DROP_CHAIN);
  b.set_const_filter_chain(&DOUBLE_OR_DROP_CHAIN);
  ApplyFilter<add_one> plus_one;
  a.add_filter(&plus_one);
  std::vector<float> seen_a;
  std::vector<float> seen_b;
  record(a, seen_a);
  record(b, seen_b);

  a.publish_state(1.5f);
  a.publish_state(-1.0f);
  b.publish_state(1.5f);

  EXPECT_EQ(seen_a, (std::vector<float>{4.0f}));
  EXPECT_EQ(seen_b, (std::vector<float>{3.0f}));
}

}  // namespace esphome::sensor::testing
