#include <gtest/gtest.h>

#include <type_traits>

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

const TriggerTarget<int> *stop_from_inside{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// The shapes build_trigger_target() generates; a direct one runs two actions
bool direct_target(TriggerTargetOp op, const int *x) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER) {
    fn_calls++;
    if (stop_from_inside != nullptr)
      stop_from_inside->stop_action();
    fn_value = *x;
  }
  return false;
}

// Called by the first step of stoppable_target; set by a test
void (*first_step_hook)(int x){nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// The shape build_trigger_target(stoppable=True) generates for two steps
bool stoppable_target(TriggerTargetOp op, const int *esphome__arg_x) {
  static uint8_t esphome__generation;
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP) {
    esphome__generation++;
    return false;
  }
  const uint8_t esphome__run = esphome__generation;
  [[maybe_unused]] const int &x = *esphome__arg_x;
  {
    fn_calls++;
    if (first_step_hook != nullptr)
      first_step_hook(x);
  }
  if (esphome__generation != esphome__run)
    return false;
  {
    fn_value = x;
  }
  return false;
}

const TriggerTarget<int> STOPPABLE{stoppable_target};

bool automation_target(TriggerTargetOp op, const int *x) { return trigger_target_automation(&hold_automation, op, x); }

// Automation<const int> must compile on the automation path
class ConstValueAction : public Action<const int> {
 public:
  void play(const int &x) override { this->value = x; }

  int value{0};
};

ConstValueAction const_action;           // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
Automation<const int> const_automation;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

bool const_automation_target(TriggerTargetOp op, const int *x) {
  return trigger_target_automation(&const_automation, op, x);
}

// Only a target built with checks_running=True can be asked, so forgetting it does not compile
template<typename T>
concept ChecksRunning = requires(const T &target) { target.is_action_running(); };
static_assert(!ChecksRunning<TriggerTarget<int>>);
static_assert(ChecksRunning<RunningTriggerTarget<int>>);
static_assert(!std::is_convertible_v<TriggerTarget<int>, RunningTriggerTarget<int>>);

}  // namespace

TEST(TriggerTargetTest, EmptyDoesNothing) {
  RunningTriggerTarget<int> target;
  EXPECT_FALSE(target.has_value());
  target.trigger(1);
  target.stop_action();
  EXPECT_FALSE(target.is_action_running());
}

TEST(TriggerTargetTest, FunctionRunsOnlyOnTriggerAndIsNeverRunning) {
  fn_value = 0;
  fn_calls = 0;
  RunningTriggerTarget<int> target(direct_target);
  EXPECT_TRUE(target.has_value());

  target.trigger(7);
  target.stop_action();

  EXPECT_FALSE(target.is_action_running());
  EXPECT_EQ(fn_value, 7);
  EXPECT_EQ(fn_calls, 1);
}

TEST(TriggerTargetTest, StopFromInsideADirectTargetRunsEveryAction) {
  fn_value = 0;
  fn_calls = 0;
  TriggerTarget<int> target(direct_target);
  stop_from_inside = &target;

  target.trigger(3);
  stop_from_inside = nullptr;

  EXPECT_EQ(fn_calls, 1);
  EXPECT_EQ(fn_value, 3);
}

TEST(TriggerTargetTest, StopFromInsideAStoppableTargetEndsTheRun) {
  fn_value = 0;
  fn_calls = 0;
  first_step_hook = [](int /*x*/) { STOPPABLE.stop_action(); };

  STOPPABLE.trigger(3);
  first_step_hook = nullptr;

  EXPECT_EQ(fn_calls, 1);
  EXPECT_EQ(fn_value, 0);

  // A stop between runs leaves the next run whole
  STOPPABLE.stop_action();
  STOPPABLE.trigger(4);
  EXPECT_EQ(fn_calls, 2);
  EXPECT_EQ(fn_value, 4);
}

TEST(TriggerTargetTest, TriggerFromInsideAStoppableTargetKeepsTheEarlierRun) {
  fn_value = 0;
  fn_calls = 0;
  first_step_hook = [](int x) {
    if (x == 1)
      STOPPABLE.trigger(2);
  };

  STOPPABLE.trigger(1);
  first_step_hook = nullptr;

  // As with an Automation, both runs finish; the outer one last
  EXPECT_EQ(fn_calls, 2);
  EXPECT_EQ(fn_value, 1);
}

TEST(TriggerTargetTest, StopThenTriggerFromInsideAStoppableTargetEndsOnlyTheEarlierRun) {
  fn_value = 0;
  fn_calls = 0;
  first_step_hook = [](int x) {
    if (x == 1) {
      STOPPABLE.stop_action();
      STOPPABLE.trigger(2);
    }
  };

  STOPPABLE.trigger(1);
  first_step_hook = nullptr;

  EXPECT_EQ(fn_calls, 2);
  EXPECT_EQ(fn_value, 2);
}

TEST(TriggerTargetTest, AutomationRunsStopsAndReportsRunning) {
  hold_automation.add_action(&hold_action);
  RunningTriggerTarget<int> target(automation_target);

  target.trigger(5);

  EXPECT_EQ(hold_action.value, 5);
  EXPECT_TRUE(target.is_action_running());
  target.stop_action();
  EXPECT_TRUE(hold_action.stopped);
  EXPECT_FALSE(target.is_action_running());

  // A parent keeps a copy as its previous action: stopping the copy stops the same automation
  TriggerTarget<int> copy = target;
  copy.trigger(6);
  EXPECT_TRUE(target.is_action_running());
  copy.stop_action();
  EXPECT_FALSE(target.is_action_running());

  target.trigger(8);
  EXPECT_EQ(hold_action.value, 8);
  EXPECT_TRUE(target.is_action_running());
}

TEST(TriggerTargetTest, ConstArgumentReachesTheAutomation) {
  const_automation.add_action(&const_action);
  TriggerTarget<const int> target(const_automation_target);

  target.trigger(9);

  EXPECT_EQ(const_action.value, 9);
}

}  // namespace esphome::testing
