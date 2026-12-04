#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/switch/switch.h"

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

static ListenerSwitch reverting;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void first(const bool &state) { seen.push_back({1, state}); }
// An on_turn_on that turns the switch off again publishes from inside the listeners
static void turn_back_off(const bool &state) {
  seen.push_back({2, state});
  if (state)
    reverting.turn_off();
}

static ConstantCallbackBlock<void(bool), 2> make_reverting_block() {
  return {nullptr,
          {CallbackBlockHeader::FLASH | 2u},
          {{&callback_function_thunk<bool>, reinterpret_cast<void *>(&first)},
           {&callback_function_thunk<bool>, reinterpret_cast<void *>(&turn_back_off)}}};
}

TEST(SwitchStateListeners, FlashListenersRunBeforeRuntimeListenersWithThePublishedState) {
  ListenerSwitch sw;
  ConstantCallbackBlock<void(bool), 2> block{nullptr,
                                             {CallbackBlockHeader::FLASH | 2u},
                                             {{&callback_function_thunk<bool>, reinterpret_cast<void *>(&first)},
                                              {&callback_function_thunk<bool>, reinterpret_cast<void *>(&first)}}};
  sw.install_listeners(block);
  sw.add_on_state_callback([](bool state) { seen.push_back({3, state}); });
  seen.clear();
  sw.publish_state(true);
  ASSERT_EQ(seen.size(), 3u);
  EXPECT_EQ(seen[0].source, 1);
  EXPECT_EQ(seen[1].source, 1);
  EXPECT_EQ(seen[2].source, 3);
  EXPECT_TRUE(seen[2].state);
}

// Every listener gets the value it was called for, even when an earlier one publishes again
TEST(SwitchStateListeners, NestedPublishKeepsEachListenersValue) {
  auto block = make_reverting_block();
  reverting.install_listeners(block);
  reverting.add_on_state_callback([](bool state) { seen.push_back({3, state}); });
  seen.clear();
  reverting.publish_state(true);
  ASSERT_EQ(seen.size(), 6u);
  // Outer publish of true: first, then the listener that turns it off
  EXPECT_EQ(seen[0].source, 1);
  EXPECT_TRUE(seen[0].state);
  EXPECT_EQ(seen[1].source, 2);
  EXPECT_TRUE(seen[1].state);
  // Nested publish of false runs every listener
  EXPECT_EQ(seen[2].source, 1);
  EXPECT_FALSE(seen[2].state);
  EXPECT_EQ(seen[3].source, 2);
  EXPECT_FALSE(seen[3].state);
  EXPECT_EQ(seen[4].source, 3);
  EXPECT_FALSE(seen[4].state);
  // Then the outer call reaches the runtime listener with its own value
  EXPECT_EQ(seen[5].source, 3);
  EXPECT_TRUE(seen[5].state);
  EXPECT_FALSE(reverting.state);
}

}  // namespace esphome::switch_::testing
