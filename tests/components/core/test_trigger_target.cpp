#include <gtest/gtest.h>

#include "esphome/core/automation.h"

namespace esphome::testing {

namespace {

int fn_value = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int fn_calls = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Keeps running after play, like a delay, until stopped
class HoldAction : public Action<int> {
 public:
  void play_complex(const int &x) override {
    this->num_running_++;
    this->value = x;
  }
  void play(const int & /*x*/) override {}
  void stop() override { this->stopped = true; }

  int value{0};
  bool stopped{false};
};

HoldAction hold_action;           // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
Automation<int> hold_automation;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// The shapes build_trigger_target() generates
bool direct_target(TriggerTargetOp op, const int *x) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER) {
    fn_value = *x;
    fn_calls++;
  }
  return false;
}

bool automation_target(TriggerTargetOp op, const int *x) { return trigger_target_automation(&hold_automation, op, x); }

}  // namespace

TEST(TriggerTargetTest, EmptyDoesNothing) {
  TriggerTarget<int> target;
  target.trigger(1);
  target.stop_action();
  EXPECT_FALSE(target.is_action_running());
}

TEST(TriggerTargetTest, FunctionRunsOnlyOnTriggerAndIsNeverRunning) {
  fn_value = 0;
  fn_calls = 0;
  TriggerTarget<int> target(direct_target);

  target.trigger(7);
  target.stop_action();

  EXPECT_FALSE(target.is_action_running());
  EXPECT_EQ(fn_value, 7);
  EXPECT_EQ(fn_calls, 1);
}

TEST(TriggerTargetTest, AutomationRunsStopsAndReportsRunning) {
  hold_automation.add_action(&hold_action);
  TriggerTarget<int> target(automation_target);

  target.trigger(5);

  EXPECT_EQ(hold_action.value, 5);
  EXPECT_TRUE(target.is_action_running());
  target.stop_action();
  EXPECT_TRUE(hold_action.stopped);
  EXPECT_FALSE(target.is_action_running());
}

}  // namespace esphome::testing
