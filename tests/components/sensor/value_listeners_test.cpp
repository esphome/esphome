#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "esphome/components/sensor/filter.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/helpers.h"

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

TEST(SensorValueListeners, RawBeforeFiltersValueAfter) {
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
  // Raw runs first, before the filters; each source runs once
  ASSERT_EQ(seen.size(), 3u);
  EXPECT_EQ(seen[0].source, 1);
  for (int source : {1, 2, 3}) {
    EXPECT_EQ(std::count_if(seen.begin(), seen.end(), [source](const Seen &s) { return s.source == source; }), 1)
        << source;
  }
  for (const auto &s : seen)
    EXPECT_EQ(s.value, s.source == 1 ? 1.5f : 3.0f) << s.source;
}

}  // namespace esphome::sensor::testing
