#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/sensor/filter.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

enum class Source : uint8_t { SOURCE_RAW, SOURCE_VALUE, SOURCE_LISTENER };

struct Seen {
  Source source;
  float value;
};

static std::vector<Seen> seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class DispatchSensor : public Sensor {
 public:
  // Flagged as codegen does for a sensor with a block
  explicit DispatchSensor(bool dispatched) {
    if (dispatched)
      this->set_dispatch_calls_();
  }
};

class DoubleFilter : public Filter {
 public:
  optional<float> new_value(float value) override { return value * 2; }
};

static DispatchSensor dispatched{true};       // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static DispatchSensor not_dispatched{false};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static DispatchSensor unfiltered{true};       // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TEST(SensorDispatch, RawBeforeFiltersValueAfterThenRuntimeListeners) {
  static DoubleFilter filter;
  dispatched.add_filter(&filter);
  dispatched.add_on_state_callback([](float value) { seen.push_back({Source::SOURCE_LISTENER, value}); });
  seen.clear();
  dispatched.publish_state(1.5f);
  ASSERT_EQ(seen.size(), 3u);
  EXPECT_EQ(seen[0].source, Source::SOURCE_RAW);
  EXPECT_EQ(seen[0].value, 1.5f);
  EXPECT_EQ(seen[1].source, Source::SOURCE_VALUE);
  EXPECT_EQ(seen[1].value, 3.0f);
  EXPECT_EQ(seen[2].source, Source::SOURCE_LISTENER);
}

TEST(SensorDispatch, SensorWithoutFiltersInAFilterBuild) {
  unfiltered.add_on_state_callback([](float value) { seen.push_back({Source::SOURCE_LISTENER, value}); });
  seen.clear();
  unfiltered.publish_state(2.0f);
  ASSERT_EQ(seen.size(), 3u);
  EXPECT_EQ(seen[0].source, Source::SOURCE_RAW);
  EXPECT_EQ(seen[1].source, Source::SOURCE_VALUE);
  EXPECT_EQ(seen[1].value, 2.0f);
  EXPECT_EQ(seen[2].source, Source::SOURCE_LISTENER);
}

TEST(SensorDispatch, SensorWithoutDispatchBlockSkipsTheCalls) {
  seen.clear();
  not_dispatched.publish_state(1.0f);
  EXPECT_TRUE(seen.empty());
}

}  // namespace esphome::sensor::testing

namespace esphome::sensor {
// Stand in for the functions codegen writes; they record every call, so a missed flag check shows
void sensor_raw_dispatch(Sensor * /*s*/, float state) { testing::seen.push_back({testing::Source::SOURCE_RAW, state}); }
void sensor_value_dispatch(Sensor * /*s*/, float state) {
  testing::seen.push_back({testing::Source::SOURCE_VALUE, state});
}
}  // namespace esphome::sensor
