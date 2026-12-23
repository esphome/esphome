#include <gtest/gtest.h>

#include "esphome/components/valve/valve.h"
#include "esphome/core/automation.h"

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

// The check codegen emits for each on_open and on_closed automation, counting runs.
struct EndState {
  Valve *valve;
  bool (Valve::*in_state)() const;
  int *count;
  bool last{false};
};

static void attach(Valve *valve, bool (Valve::*in_state)() const, int *count) {
  auto *ctx = new EndState{valve, in_state, count};  // NOLINT(cppcoreguidelines-owning-memory)
  valve->add_on_state_callback([ctx]() {
    if (internal::change_trigger::entered(ctx->last, (ctx->valve->*ctx->in_state)()))
      ++*ctx->count;
  });
}

class ValveTriggersTest : public ::testing::Test {
 protected:
  void SetUp() override {
    attach(&this->valve_, &Valve::is_fully_open, &this->opened_);
    attach(&this->valve_, &Valve::is_fully_closed, &this->closed_);
  }

  TestValve valve_;
  int opened_{0};
  int closed_{0};
};

// Each end runs once per arrival, not on every publish while the valve stays there.
TEST_F(ValveTriggersTest, EachEndRunsOncePerArrival) {
  this->valve_.publish(VALVE_CLOSED, VALVE_OPERATION_IDLE);
  this->valve_.publish(0.3f, VALVE_OPERATION_OPENING);
  this->valve_.publish(VALVE_OPEN, VALVE_OPERATION_OPENING);
  this->valve_.publish(VALVE_OPEN, VALVE_OPERATION_IDLE);
  this->valve_.publish(0.6f, VALVE_OPERATION_CLOSING);
  this->valve_.publish(VALVE_CLOSED, VALVE_OPERATION_IDLE);
  EXPECT_EQ(this->opened_, 1);
  EXPECT_EQ(this->closed_, 2);
}

}  // namespace esphome::valve::testing
