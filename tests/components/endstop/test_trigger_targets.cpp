#include <gtest/gtest.h>

#include <string>

#include "esphome/components/endstop/endstop_cover.h"

namespace esphome::endstop::testing {

namespace {

std::string events;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Logs a trigger as the target's letter and a stop as '-' plus the letter
template<char NAME> void record(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    events += '-';
  events += NAME;
}

EndstopCover *nested_cover{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// An open action that stops the cover from inside, like an automation kept running after a cover.stop
void open_then_stop(TriggerTargetOp op) {
  record<'O'>(op);
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER)
    nested_cover->make_call().set_command_stop().perform();
}

}  // namespace

TEST(EndstopCoverTest, StopsThePreviousActionBeforeTheNextOne) {
  events.clear();
  binary_sensor::BinarySensor open_endstop;
  binary_sensor::BinarySensor close_endstop;
  EndstopCover cover;
  cover.set_open_endstop_binary_sensor(&open_endstop);
  cover.set_close_endstop_binary_sensor(&close_endstop);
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

TEST(EndstopCoverTest, NestedStopDoesNotStopTheRestartedAction) {
  events.clear();
  binary_sensor::BinarySensor open_endstop;
  binary_sensor::BinarySensor close_endstop;
  EndstopCover cover;
  nested_cover = &cover;
  cover.set_open_endstop_binary_sensor(&open_endstop);
  cover.set_close_endstop_binary_sensor(&close_endstop);
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.set_open_action(TriggerTarget<>(open_then_stop));
  cover.set_close_action(TriggerTarget<>(record<'C'>));
  cover.set_stop_action(TriggerTarget<>(record<'S'>));
  cover.position = 0.5f;

  cover.make_call().set_command_open().perform();
  EXPECT_EQ(events, "OS");
  // The nested stop counts the time since boot as travel; move the cover back
  cover.position = 0.5f;
  // The open action is stopped once before it runs again, not by its own nested stop
  cover.make_call().set_command_open().perform();
  EXPECT_EQ(events, "OS-OOS");
  nested_cover = nullptr;
}

}  // namespace esphome::endstop::testing
