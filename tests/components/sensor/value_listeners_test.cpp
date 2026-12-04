#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/sensor/filter.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::sensor::testing {

struct Seen {
  int source;
  float value;
};

static std::vector<Seen> seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void on_raw(const float &value) { seen.push_back({1, value}); }
static void on_value(const float &value) { seen.push_back({2, value}); }

using Block = ConstantCallbackBlock<void(float), 1>;

class ListenerSensor : public Sensor {
 public:
  // As generated setup() does: point the raw and value callbacks at their constant blocks
  void install_listeners(Block &raw, Block &value) {
    raw.manager = &this->raw_callback_;
    value.manager = &this->callback_;
    callback_blocks_install(&raw, 1);
    callback_blocks_install(&value, 1);
  }
};

class DoubleFilter : public Filter {
 public:
  optional<float> new_value(float value) override { return value * 2; }
};

TEST(SensorValueListeners, RawBeforeFiltersValueAfterThenRuntimeListeners) {
  // The blocks outlive the sensor, whose callback managers still point at them when it is destroyed
  Block raw{nullptr,
            {CallbackBlockHeader::FLASH | 1u},
            {{&callback_function_thunk<float>, reinterpret_cast<void *>(&on_raw)}}};
  Block value{nullptr,
              {CallbackBlockHeader::FLASH | 1u},
              {{&callback_function_thunk<float>, reinterpret_cast<void *>(&on_value)}}};
  ListenerSensor sensor;
  sensor.install_listeners(raw, value);
  static DoubleFilter filter;
  sensor.add_filter(&filter);
  sensor.add_on_state_callback([](float x) { seen.push_back({3, x}); });

  seen.clear();
  sensor.publish_state(1.5f);
  ASSERT_EQ(seen.size(), 3u);
  EXPECT_EQ(seen[0].source, 1);
  EXPECT_EQ(seen[0].value, 1.5f);
  EXPECT_EQ(seen[1].source, 2);
  EXPECT_EQ(seen[1].value, 3.0f);
  EXPECT_EQ(seen[2].source, 3);
  EXPECT_EQ(seen[2].value, 3.0f);
}

TEST(SensorValueListeners, SensorWithoutListenersPublishes) {
  ListenerSensor sensor;
  seen.clear();
  sensor.publish_state(2.0f);
  EXPECT_TRUE(seen.empty());
  EXPECT_EQ(sensor.state, 2.0f);
}

}  // namespace esphome::sensor::testing
