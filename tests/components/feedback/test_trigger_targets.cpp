#include <gtest/gtest.h>

#include <string>

#include "esphome/components/feedback/feedback_cover.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::feedback::testing {

namespace {

std::string events;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Logs a trigger as the target's letter and a stop as '-' plus the letter
template<char NAME> void record(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    events += '-';
  events += NAME;
}

void run_scheduler_after(uint32_t ms) {
  delay(ms);
  App.scheduler.call(millis());
}

// Open, then reverse with a 10 ms direction change wait
void open_then_reverse(FeedbackCover &cover) {
  events.clear();
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.set_direction_change_waittime(10);
  cover.set_open_action(TriggerTarget<>(record<'O'>));
  cover.set_close_action(TriggerTarget<>(record<'C'>));
  cover.set_stop_action(TriggerTarget<>(record<'S'>));
  cover.position = 0.5f;

  cover.make_call().set_command_open().perform();
  cover.make_call().set_command_close().perform();
}

}  // namespace

TEST(FeedbackCoverTest, StopsThePreviousActionBeforeTheNextOne) {
  events.clear();
  FeedbackCover cover;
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

TEST(FeedbackCoverTest, ReversingStopsThenRunsTheNewDirectionAfterTheWait) {
  FeedbackCover cover;
  open_then_reverse(cover);
  EXPECT_EQ(events, "O-OS");
  run_scheduler_after(30);
  EXPECT_EQ(events, "O-OS-SC");
}

TEST(FeedbackCoverTest, StopDuringTheWaitStopsOnlyTheStopAction) {
  FeedbackCover cover;
  open_then_reverse(cover);
  cover.make_call().set_command_stop().perform();
  EXPECT_EQ(events, "O-OS-SS");
  // The pending close was cancelled
  run_scheduler_after(30);
  EXPECT_EQ(events, "O-OS-SS");
}

}  // namespace esphome::feedback::testing
