#include <gtest/gtest.h>

#include "esphome/components/copy/switch/copy_switch.h"

namespace esphome::copy::testing {

class SourceSwitch : public switch_::Switch {
 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

TEST(CopySwitch, FollowsTheSourceOnlyOnceSetUp) {
  SourceSwitch source;
  CopySwitch copy;
  copy.set_source_switch(&source);

  // The source's boot restore runs before the copy's setup and must not reach it
  source.publish_state(true);
  copy.on_source_state(true);
  EXPECT_FALSE(copy.has_state());

  // setup() copies the source's state, later changes follow the published value
  copy.call();
  EXPECT_TRUE(copy.state);
  copy.on_source_state(false);
  EXPECT_FALSE(copy.state);
}

}  // namespace esphome::copy::testing
