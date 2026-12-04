#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/switch/switch.h"

namespace esphome::switch_::testing {

class DispatchSwitch : public Switch {
 public:
  // As codegen configures it: only a switch with a block in the dispatch function has the flag
  explicit DispatchSwitch(bool dispatched) {
    this->configure_entity_("switch", 0, dispatched ? 1U << ENTITY_FIELD_DISPATCH_SHIFT : 0);
  }

 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

struct Seen {
  bool from_dispatch;
  bool state;
};

static std::vector<Seen> seen;          // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static DispatchSwitch listened{true};   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static DispatchSwitch reverting{true};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static DispatchSwitch not_dispatched{false};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TEST(SwitchStateDispatch, SwitchWithoutDispatchBlockSkipsTheCall) {
  seen.clear();
  not_dispatched.publish_state(true);
  EXPECT_TRUE(seen.empty());
}

TEST(SwitchStateDispatch, RunsBeforeRuntimeListeners) {
  listened.add_on_state_callback([](bool state) { seen.push_back({false, state}); });
  seen.clear();
  listened.publish_state(true);
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_TRUE(seen[0].from_dispatch);
  EXPECT_TRUE(seen[0].state);
  EXPECT_FALSE(seen[1].from_dispatch);
  EXPECT_TRUE(seen[1].state);
}

// An on_turn_on that turns the switch off again publishes from inside the dispatch
TEST(SwitchStateDispatch, ListenerThatRevertsPublishesAgain) {
  seen.clear();
  reverting.publish_state(true);
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_TRUE(seen[0].state);
  EXPECT_FALSE(seen[1].state);
  EXPECT_FALSE(reverting.state);
}

}  // namespace esphome::switch_::testing

namespace esphome::switch_ {
// Stands in for the function codegen writes from the YAML automations and codegen listeners
void switch_state_dispatch(Switch *s, bool state) {
  if (s == &testing::listened) {
    testing::seen.push_back({true, state});
    return;
  }
  if (s == &testing::reverting) {
    testing::seen.push_back({true, state});
    if (state)
      testing::reverting.turn_off();
    return;
  }
  // Only reached if publish_state() skipped the flag check
  testing::seen.push_back({true, state});
}
}  // namespace esphome::switch_
