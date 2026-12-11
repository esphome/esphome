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

// Set by the test that owns them, so --gtest_repeat never adds an action twice
Automation<int> *hold_automation{nullptr};         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
Automation<const int> *const_automation{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

const TriggerTarget<int> *stop_from_inside{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// The bodies build_trigger_target() generates for two steps
void direct_body(const int &x) {
  {
    fn_calls++;
    if (stop_from_inside != nullptr)
      stop_from_inside->stop_action();
  }
  {
    fn_value = x;
  }
}

// Called by the first step of stoppable_body; set by a test
void (*first_step_hook)(int x){nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// With stoppable=True
void stoppable_body(const uint8_t &running, const int &x) {
  {
    fn_calls++;
    if (first_step_hook != nullptr)
      first_step_hook(x);
  }
  if (!running)
    return;
  {
    fn_value = x;
  }
}

const TriggerTarget<int> STOPPABLE{trigger_target_stoppable<stoppable_body, int>};

const char *str_value{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void str_body(const char *const &x) { str_value = x; }

bool automation_target(TriggerTargetOp op, const int *x) { return trigger_target_automation(hold_automation, op, x); }

// Automation<const int> must compile on the automation path
class ConstValueAction : public Action<const int> {
 public:
  void play(const int &x) override { this->value = x; }

  int value{0};
};

bool running_automation_target(TriggerTargetOp op, const int *x) {
  return trigger_target_automation<true>(hold_automation, op, x);
}

// Only a target built with checks_running=True can be asked, so forgetting it does not compile
template<typename T>
concept ChecksRunning = requires(const T &target) { target.is_action_running(); };
static_assert(!ChecksRunning<TriggerTarget<int>>);
static_assert(ChecksRunning<RunningTriggerTarget<int>>);
static_assert(!std::is_convertible_v<TriggerTarget<int>, RunningTriggerTarget<int>>);

bool const_automation_target(TriggerTargetOp op, const int *x) {
  return trigger_target_automation(const_automation, op, x);
}

}  // namespace

TEST(TriggerTargetTest, EmptyDoesNothing) {
  TriggerTarget<int> target;
  EXPECT_FALSE(target.has_value());
  target.trigger(1);
  target.stop_action();
}

TEST(TriggerTargetTest, DirectFunctionRunsOnlyOnTriggerAndCannotBeCutShort) {
  fn_value = 0;
  fn_calls = 0;
  TriggerTarget<int> target(trigger_target_call<direct_body, int>);
  EXPECT_TRUE(target.has_value());
  stop_from_inside = &target;

  target.trigger(7);
  stop_from_inside = nullptr;
  target.stop_action();

  EXPECT_EQ(fn_value, 7);
  EXPECT_EQ(fn_calls, 1);
}

struct FromInsideCase {
  const char *name;
  void (*first_step_hook)(int x);
  int fn_calls;
  int fn_value;
};

// What the first step of run 1 does, and the expected calls and value
const FromInsideCase FROM_INSIDE_CASES[] = {
    // The rest of the stopped run is skipped
    {"Stop", [](int /*x*/) { STOPPABLE.stop_action(); }, 1, 0},
    // As with an Automation, both runs finish; the outer one last
    {"Trigger",
     [](int x) {
       if (x == 1)
         STOPPABLE.trigger(2);
     },
     2, 1},
    // The stop ends only the earlier run
    {"StopThenTrigger",
     [](int x) {
       if (x == 1) {
         STOPPABLE.stop_action();
         STOPPABLE.trigger(2);
       }
     },
     2, 2},
    // As Automation::stop() does, a stop inside the nested run ends the outer one too
    {"StopInsideNestedRun",
     [](int x) {
       if (x == 1) {
         STOPPABLE.trigger(2);
       } else {
         STOPPABLE.stop_action();
       }
     },
     2, 0},
};

TEST(TriggerTargetTest, FromInsideAStoppableTarget) {
  for (const auto &test_case : FROM_INSIDE_CASES) {
    SCOPED_TRACE(test_case.name);
    fn_value = 0;
    fn_calls = 0;
    first_step_hook = test_case.first_step_hook;

    STOPPABLE.trigger(1);
    first_step_hook = nullptr;

    EXPECT_EQ(fn_calls, test_case.fn_calls);
    EXPECT_EQ(fn_value, test_case.fn_value);

    // A stop between runs leaves the next run whole
    STOPPABLE.stop_action();
    STOPPABLE.trigger(4);
    EXPECT_EQ(fn_calls, test_case.fn_calls + 1);
    EXPECT_EQ(fn_value, 4);
  }
}

TEST(TriggerTargetTest, PointerArgumentReachesTheFunction) {
  static const char *const TEXT = "on";
  str_value = nullptr;
  TriggerTarget<const char *> target(trigger_target_call<str_body, const char *>);

  target.trigger(TEXT);

  EXPECT_EQ(str_value, TEXT);
}

TEST(TriggerTargetTest, AutomationRunsAndStops) {
  HoldAction hold_action;
  Automation<int> automation;
  automation.add_action(&hold_action);
  hold_automation = &automation;
  TriggerTarget<int> target(automation_target);

  target.trigger(5);

  EXPECT_EQ(hold_action.value, 5);
  EXPECT_TRUE(automation.is_running());
  target.stop_action();
  EXPECT_TRUE(hold_action.stopped);
  EXPECT_FALSE(automation.is_running());

  // Stopping a copy stops the same automation
  TriggerTarget<int> copy = target;
  copy.trigger(6);
  EXPECT_TRUE(automation.is_running());
  copy.stop_action();
  EXPECT_FALSE(automation.is_running());

  target.trigger(8);
  EXPECT_EQ(hold_action.value, 8);
  EXPECT_TRUE(automation.is_running());
  target.stop_action();
  hold_automation = nullptr;
}

TEST(TriggerTargetTest, RunningTargetReportsOnlyAKeptAutomation) {
  EXPECT_FALSE(RunningTriggerTarget<int>().is_action_running());

  fn_calls = 0;
  RunningTriggerTarget<int> inline_target(trigger_target_call<direct_body, int>);
  inline_target.trigger(1);
  EXPECT_FALSE(inline_target.is_action_running());
  // Asked from outside a run, a stoppable one answers false and runs nothing
  RunningTriggerTarget<int> stoppable_target(trigger_target_stoppable<stoppable_body, int>);
  EXPECT_FALSE(stoppable_target.is_action_running());
  EXPECT_EQ(fn_calls, 1);
  stoppable_target.trigger(2);
  EXPECT_EQ(fn_calls, 2);

  HoldAction hold_action;
  Automation<int> automation;
  automation.add_action(&hold_action);
  hold_automation = &automation;
  RunningTriggerTarget<int> target(running_automation_target);

  target.trigger(5);
  EXPECT_TRUE(target.is_action_running());
  target.stop_action();
  EXPECT_FALSE(target.is_action_running());
  hold_automation = nullptr;
}

TEST(TriggerTargetTest, ConstArgumentReachesTheAutomation) {
  ConstValueAction const_action;
  Automation<const int> automation;
  automation.add_action(&const_action);
  const_automation = &automation;
  TriggerTarget<const int> target(const_automation_target);

  target.trigger(9);

  EXPECT_EQ(const_action.value, 9);
  const_automation = nullptr;
}

}  // namespace esphome::testing
