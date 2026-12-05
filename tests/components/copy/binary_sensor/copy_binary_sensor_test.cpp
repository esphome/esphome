#include <gtest/gtest.h>

#include "esphome/components/copy/binary_sensor/copy_binary_sensor.h"

namespace esphome::copy::testing {

TEST(CopyBinarySensor, FollowsTheSourceOnlyOnceSetUp) {
  binary_sensor::BinarySensor source;
  CopyBinarySensor copy;
  copy.set_source_binary_sensor(&source);

  // The source's first state can arrive before the copy's setup and must not reach it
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
