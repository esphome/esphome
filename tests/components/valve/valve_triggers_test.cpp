#include <gtest/gtest.h>

#include "esphome/components/valve/valve.h"

namespace esphome::valve::testing {

class TestValve final : public Valve {
 public:
  ValveTraits get_traits() override {
    ValveTraits traits;
    traits.set_supports_position(true);
    return traits;
  }
  void publish(float position, ValveOperation operation) {
    this->position = position;
    this->current_operation = operation;
    this->publish_state(false);
  }

 protected:
  void control(const ValveCall & /*call*/) override {}
};

// The edge test codegen emits for each end
static bool entered(bool &last, bool now) {
  const bool was = last;
  last = now;
  return now && !was;
}

// Each end runs once per arrival, not on every publish while the valve stays there.
TEST(ValveTriggersTest, EachEndRunsOncePerArrival) {
  TestValve valve;
  int opened = 0;
  int closed = 0;
  bool open_last = false;
  bool closed_last = false;
  valve.add_on_state_callback([&]() {
    if (entered(open_last, valve.is_fully_open()))
      ++opened;
    if (entered(closed_last, valve.is_fully_closed()))
      ++closed;
  });

  valve.publish(VALVE_CLOSED, VALVE_OPERATION_IDLE);
  valve.publish(0.3f, VALVE_OPERATION_OPENING);
  valve.publish(VALVE_OPEN, VALVE_OPERATION_OPENING);
  valve.publish(VALVE_OPEN, VALVE_OPERATION_IDLE);
  valve.publish(0.6f, VALVE_OPERATION_CLOSING);
  valve.publish(VALVE_CLOSED, VALVE_OPERATION_IDLE);
  EXPECT_EQ(opened, 1);
  EXPECT_EQ(closed, 2);
}

}  // namespace esphome::valve::testing
