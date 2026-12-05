#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <vector>

#include "esphome/components/switch/switch.h"
#include "../listener_block_testing.h"

namespace esphome::switch_::testing {

using esphome::listener_testing::install_listener_block;
using esphome::listener_testing::listener_block;

struct Seen {
  int source;
  bool state;
};

static std::vector<Seen> seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class ListenerSwitch : public Switch {
 public:
  // As generated setup() does: point the state callbacks at a constant block
  void install_listeners(ConstantCallbackBlock<void(bool), 2> &block) {
    install_listener_block(this->state_callback_, block);
  }

 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

static void first(const bool &state);
static void turn_back_off(const bool &state);

// Declared before the switch so it outlives it, as a block in flash does
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static auto reverting_block = listener_block<bool>(&first, &turn_back_off);
static ListenerSwitch reverting;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void first(const bool &state) { seen.push_back({1, state}); }
// An on_turn_on that turns the switch off again publishes from inside the listeners
static void turn_back_off(const bool &state) {
  seen.push_back({2, state});
  if (state)
    reverting.turn_off();
}

// Every listener in source `source` saw the nested false and the outer true
static void expect_both_states(std::initializer_list<int> sources) {
  for (int source : sources) {
    std::vector<bool> states;
    for (const auto &s : seen) {
      if (s.source == source)
        states.push_back(s.state);
    }
    std::sort(states.begin(), states.end());
    EXPECT_EQ(states, (std::vector<bool>{false, true})) << source;
  }
}

// Every listener gets the value it was called for, even when an earlier one publishes again: first straight
// from the flash block, then with a callback added at run time
TEST(SwitchStateListeners, NestedPublishKeepsEachListenersValue) {
  reverting.install_listeners(reverting_block);
  seen.clear();
  reverting.publish_state(true);
  ASSERT_EQ(seen.size(), 4u);
  expect_both_states({1, 2});
  EXPECT_FALSE(reverting.state);

  reverting.add_on_state_callback([](bool state) { seen.push_back({3, state}); });
  seen.clear();
  reverting.publish_state(true);
  ASSERT_EQ(seen.size(), 6u);
  expect_both_states({1, 2, 3});
  EXPECT_FALSE(reverting.state);
}

}  // namespace esphome::switch_::testing
