#include <gtest/gtest.h>

#include "esphome/components/light/light_state.h"
#include "esphome/components/light/base_light_effects.h"
#include "esphome/core/automation.h"

// Pins when the automation effect runs its sequence, for both shapes build_trigger_target() generates.

namespace esphome::light::testing {

namespace {

int inline_runs = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Keeps running after play, like a delay, until stopped
class HoldAction : public Action<> {
 public:
  void play_complex() override {
    this->num_running_++;
    this->plays++;
  }
  void play() override {}
  void stop() override { this->stops++; }

  int plays{0};
  int stops{0};
};

// Set by the test that owns it, so --gtest_repeat never adds an action twice
Automation<> *hold_automation{nullptr};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

bool inline_sequence(TriggerTargetOp op) {
  if (op != TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER)
    return false;
  inline_runs++;
  return false;
}

bool held_sequence(TriggerTargetOp op) { return trigger_target_automation<true>(hold_automation, op); }

}  // namespace

TEST(AutomationLightEffectTest, InlineSequenceRunsOnEveryApply) {
  inline_runs = 0;
  AutomationLightEffect effect("Inline");
  effect.set_sequence(RunningTriggerTarget<>(inline_sequence));

  effect.apply();
  effect.apply();
  effect.apply();
  EXPECT_EQ(inline_runs, 3);
}

TEST(AutomationLightEffectTest, RunningSequenceIsNotRestartedUntilStopped) {
  HoldAction hold_action;
  Automation<> automation;
  automation.add_action(&hold_action);
  hold_automation = &automation;
  AutomationLightEffect effect("Held");
  effect.set_sequence(RunningTriggerTarget<>(held_sequence));

  effect.apply();
  effect.apply();
  EXPECT_EQ(hold_action.plays, 1);

  effect.stop();
  EXPECT_EQ(hold_action.stops, 1);

  effect.apply();
  EXPECT_EQ(hold_action.plays, 2);
  effect.stop();
  hold_automation = nullptr;
}

}  // namespace esphome::light::testing
