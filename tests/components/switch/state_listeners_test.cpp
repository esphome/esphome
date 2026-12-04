#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "esphome/components/switch/switch.h"
#include "esphome/core/helpers.h"

namespace esphome::switch_::testing {

struct Seen {
  int source;
  bool state;
};

static std::vector<Seen> seen;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class ListenerSwitch : public Switch {
 public:
  // As generated setup() does: point the state callbacks at a constant block
  void install_listeners(ConstantCallbackBlock<void(bool), 2> &record) {
    record.manager = &this->state_callback_;
    callback_blocks_install(&record, 1);
  }

 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

static void first(const bool &state);
static void turn_back_off(const bool &state);

// Declared before the switch so it outlives it, as a block in flash does
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static ConstantCallbackBlock<void(bool), 2> reverting_block{
    nullptr,
    {CallbackBlockHeader::FLASH | 2u},
    {{&callback_function_thunk<bool>, reinterpret_cast<void *>(&first)},
     {&callback_function_thunk<bool>, reinterpret_cast<void *>(&turn_back_off)}}};
static ListenerSwitch reverting;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void first(const bool &state) { seen.push_back({1, state}); }
// An on_turn_on that turns the switch off again publishes from inside the listeners
static void turn_back_off(const bool &state) {
  seen.push_back({2, state});
  if (state)
    reverting.turn_off();
}

// Every listener gets the value it was called for, even when an earlier one publishes again
TEST(SwitchStateListeners, NestedPublishKeepsEachListenersValue) {
  reverting.install_listeners(reverting_block);
  reverting.add_on_state_callback([](bool state) { seen.push_back({3, state}); });
  seen.clear();
  reverting.publish_state(true);
  ASSERT_EQ(seen.size(), 6u);
  // Each listener sees the nested false and the outer true
  for (int source : {1, 2, 3}) {
    std::vector<bool> states;
    for (const auto &s : seen) {
      if (s.source == source)
        states.push_back(s.state);
    }
    std::sort(states.begin(), states.end());
    EXPECT_EQ(states, (std::vector<bool>{false, true})) << source;
  }
  EXPECT_FALSE(reverting.state);
}

}  // namespace esphome::switch_::testing
