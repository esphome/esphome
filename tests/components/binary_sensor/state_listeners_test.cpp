#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "../listener_block_testing.h"

namespace esphome::binary_sensor::testing {

using esphome::listener_testing::install_listener_block;
using esphome::listener_testing::listener_block;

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
  void install_listeners(Block &block) { install_listener_block(this->state_callbacks_, block); }
};

// Declared before the sensor so it outlives it, as a block in flash does
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static Block block = listener_block<bool>(&first, &second);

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
