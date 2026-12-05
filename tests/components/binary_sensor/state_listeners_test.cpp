#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/helpers.h"

namespace esphome::binary_sensor::testing {

struct Seen {
  int source;
  bool state;
  bool operator==(const Seen &other) const { return this->source == other.source && this->state == other.state; }
};

static std::vector<Seen> seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void first(const bool &state) { seen.push_back({1, state}); }
static void second(const bool &state) { seen.push_back({2, state}); }

using Block = ConstantCallbackBlock<void(bool), 2>;

class ListenerBinarySensor : public BinarySensor {
 public:
  // As generated setup() does: point the state callbacks at a constant block
  void install_listeners(Block &record) {
    record.manager = &this->state_callbacks_;
    callback_blocks_install(&record, 1);
  }
};

// Declared before the sensor so it outlives it, as a block in flash does
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static Block block{nullptr,
                   {CallbackBlockHeader::FLASH | 2u},
                   {{&callback_function_thunk<bool>, reinterpret_cast<void *>(&first)},
                    {&callback_function_thunk<bool>, reinterpret_cast<void *>(&second)}}};

// The flash listeners run in order before callbacks added at run time, and keep the initial state rule
TEST(BinarySensorStateListeners, FlashBlockThenRuntimeCallbacks) {
  ListenerBinarySensor sensor;
  sensor.set_trigger_on_initial_state(false);
  sensor.install_listeners(block);
  sensor.add_on_state_callback([](bool state) { seen.push_back({3, state}); });
  seen.clear();

  sensor.publish_state(true);
  EXPECT_TRUE(seen.empty());
  sensor.publish_state(true);
  EXPECT_TRUE(seen.empty());
  sensor.publish_state(false);
  EXPECT_EQ(seen, (std::vector<Seen>{{1, false}, {2, false}, {3, false}}));
  // An unknown state reaches no state listener
  seen.clear();
  sensor.invalidate_state();
  EXPECT_TRUE(seen.empty());
}

}  // namespace esphome::binary_sensor::testing
