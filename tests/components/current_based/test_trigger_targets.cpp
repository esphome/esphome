#include <gtest/gtest.h>

#include <string>

#include "esphome/components/current_based/current_based_cover.h"

namespace esphome::current_based::testing {

namespace {

std::string events;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Logs a trigger as the target's letter and a stop as '-' plus the letter
template<char NAME> bool record(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER) {
    events += NAME;
  } else if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP) {
    events += '-';
    events += NAME;
  }
  return false;
}

}  // namespace

TEST(CurrentBasedCoverTest, StopsThePreviousActionBeforeTheNextOne) {
  events.clear();
  sensor::Sensor open_sensor;
  sensor::Sensor close_sensor;
  CurrentBasedCover cover;
  cover.set_open_sensor(&open_sensor);
  cover.set_close_sensor(&close_sensor);
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.set_open_action(TriggerTarget<>(record<'O'>));
  cover.set_close_action(TriggerTarget<>(record<'C'>));
  cover.set_stop_action(TriggerTarget<>(record<'S'>));
  cover.position = 0.5f;

  cover.make_call().set_command_open().perform();
  EXPECT_EQ(events, "O");
  cover.make_call().set_command_close().perform();
  EXPECT_EQ(events, "O-OC");
  cover.make_call().set_command_stop().perform();
  EXPECT_EQ(events, "O-OC-CS");
}

}  // namespace esphome::current_based::testing
