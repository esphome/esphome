#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/switch/switch.h"

namespace esphome::switch_::testing {

class PlainSwitch : public Switch {
 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

// A listener that turns the switch back off from inside its own dispatch: later listeners still get the
// value each publish started with, nested OFF first and then the outer ON, as they did before the lists
// took references.
TEST(SwitchRepublish, LaterListenerSeesEachPublishedValue) {
  PlainSwitch sw;
  std::vector<bool> seen;
  sw.add_on_state_callback([&sw](bool state) {
    if (state)
      sw.publish_state(false);
  });
  sw.add_on_state_callback([&seen](bool state) { seen.push_back(state); });
  sw.publish_state(true);
  EXPECT_EQ(seen, (std::vector<bool>{false, true}));
  EXPECT_FALSE(sw.state);
}

}  // namespace esphome::switch_::testing
