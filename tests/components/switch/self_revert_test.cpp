#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/switch/switch.h"

// These tests drive the deprecated runtime listeners
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

namespace esphome::switch_::testing {

class PlainSwitch : public Switch {
 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

struct Counts {
  int on_turn_on{0};
  int on_turn_off{0};
};

// Listeners in the order codegen registers on_turn_on before on_turn_off; each filters like its trigger.
static void add_triggers(PlainSwitch &sw, Counts &counts, bool revert_on, bool revert_off) {
  sw.add_on_state_callback([&sw, &counts, revert_on](bool state) {
    if (!state)
      return;
    ++counts.on_turn_on;
    if (revert_on)
      sw.turn_off();
  });
  sw.add_on_state_callback([&sw, &counts, revert_off](bool state) {
    if (state)
      return;
    ++counts.on_turn_off;
    if (revert_off)
      sw.turn_on();
  });
}

TEST(SwitchSelfRevert, OnTurnOnThatTurnsOffRunsEachTriggerOnce) {
  PlainSwitch sw;
  Counts counts;
  add_triggers(sw, counts, true, false);
  sw.turn_on();
  EXPECT_EQ(counts.on_turn_on, 1);
  EXPECT_EQ(counts.on_turn_off, 1);
  EXPECT_FALSE(sw.state);
}

TEST(SwitchSelfRevert, OnTurnOffThatTurnsOnRunsEachTriggerOnce) {
  PlainSwitch sw;
  Counts counts;
  add_triggers(sw, counts, false, true);
  // The reverting on_turn_off is the last trigger, so a later listener is what can see a wrong value
  std::vector<bool> seen;
  sw.add_on_state_callback([&seen](bool state) { seen.push_back(state); });
  sw.publish_state(true);
  counts = {};
  seen.clear();
  sw.turn_off();
  EXPECT_EQ(counts.on_turn_off, 1);
  EXPECT_EQ(counts.on_turn_on, 1);
  EXPECT_EQ(seen, (std::vector<bool>{true, false}));
  EXPECT_TRUE(sw.state);
}

// A listener after the one that reverts still gets the value each publish started with.
TEST(SwitchSelfRevert, LaterListenerSeesEachPublishedValue) {
  PlainSwitch sw;
  std::vector<bool> seen;
  sw.add_on_state_callback([&sw](bool state) {
    if (state)
      sw.turn_off();
  });
  sw.add_on_state_callback([&seen](bool state) { seen.push_back(state); });
  sw.turn_on();
  EXPECT_EQ(seen, (std::vector<bool>{false, true}));
  EXPECT_FALSE(sw.state);
}

}  // namespace esphome::switch_::testing

#pragma GCC diagnostic pop
