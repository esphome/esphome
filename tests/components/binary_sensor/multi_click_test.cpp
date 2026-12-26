#include <gtest/gtest.h>

#include "esphome/components/binary_sensor/automation.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/application.h"

namespace esphome::binary_sensor::testing {

static constexpr MultiClickTriggerEvent PRESS_TIMING[] = {{1, 50, 350}};
static constexpr MultiClickAutomation PRESS_AUTOMATION[] = {{PRESS_TIMING, []() {}, 1000, 1}};

TEST(MultiClickTest, StateBeforeSetupIsIgnored) {
  BinarySensor sensor;
  MultiClickState states[1]{};
  PressTracker tracker(&sensor, PRESS_AUTOMATION, states, 1);
  // The listener block is live before setup(); the state machine must not start
  tracker.on_state(true);
  EXPECT_EQ(states[0].at_index, 0);

  tracker.call();  // Runs setup()
  ASSERT_TRUE(tracker.is_ready());
  // Not a duplicate: the state before setup() was not recorded
  tracker.on_state(true);
  EXPECT_EQ(states[0].at_index, 1);

  for (uint32_t id = 0; id < 2; id++)
    App.scheduler.cancel_timeout(&tracker, id);
}

}  // namespace esphome::binary_sensor::testing
