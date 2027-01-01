#include <gtest/gtest.h>

#include <string>

#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::light::testing {

namespace {

class BrightnessOutput final : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::BRIGHTNESS});
    return traits;
  }
  void write_state(LightState *state) override {}
};

char reason_char(LightPublishReason reason) {
  switch (reason) {
    case LightPublishReason::LIGHT_PUBLISH_REASON_CALL:
      return 'C';
    case LightPublishReason::LIGHT_PUBLISH_REASON_TRANSITION_STEP:
      return 'S';
    case LightPublishReason::LIGHT_PUBLISH_REASON_TRANSITION_END:
      return 'E';
    case LightPublishReason::LIGHT_PUBLISH_REASON_FLASH_END:
      return 'F';
  }
  return '?';
}

// Records one character per publish; a run of steps is one 'S', since their count depends on timing
void record(std::string &out, const LightState &state) {
  const char c = reason_char(state.get_publish_reason());
  if (c == 'S' && !out.empty() && out.back() == 'S')
    return;
  out += c;
}

// One pass of the light's loop, with the loop time the interval is measured against
void loop_once(LightState &state) {
  LoopBlockingGuard clock{&state, nullptr, millis()};
  state.loop();
}

void run_to_end(LightState &state) {
  for (int i = 0; i < 100 && state.is_transitioning(); i++) {
    delay(5);
    loop_once(state);
  }
  loop_once(state);
}

// Each character is one step: n a call that changes nothing, b a call to a new brightness, t a 100 ms
// transition, f a 50 ms flash, m a 100 ms brightness move to 0%, E runs the loop until the transition or flash ends.
struct ReasonCase {
  const char *name;
  uint32_t publish_interval;
  const char *steps;
  const char *publishes;
};

class LightPublishReasonSequence : public ::testing::TestWithParam<ReasonCase> {};

TEST_P(LightPublishReasonSequence, ReportsWhyEachPublishHappens) {
  const auto &param = GetParam();
  BrightnessOutput output;
  LightState state(&output);
  state.set_transition_state_publish_interval(param.publish_interval);
  state.setup();
  state.loop();
  state.turn_on().set_brightness(0.5f).set_transition_length(0).perform();
  state.loop();

  std::string publishes;
  state.add_remote_values_callback([&publishes, &state]() { record(publishes, state); });
  float brightness = 0.5f;
  for (const char *step = param.steps; *step != '\0'; step++) {
    LoopBlockingGuard clock{nullptr, nullptr, millis()};
    switch (*step) {
      case 'n':
        state.turn_on().set_brightness(brightness).set_transition_length(0).perform();
        break;
      case 'b':
        brightness += 0.1f;
        state.turn_on().set_brightness(brightness).set_transition_length(0).perform();
        break;
      case 't':
        brightness += 0.1f;
        state.turn_on().set_brightness(brightness).set_transition_length(100).perform();
        break;
      case 'f':
        state.turn_on().set_brightness(1.0f).set_flash_length(50).perform();
        break;
      case 'm': {
        auto call = state.make_call();
        call.set_state(true).set_brightness(0.0f).set_transition_length(100);
        state.perform_move(call, state.get_shown_values(), LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS);
        break;
      }
      default:
        run_to_end(state);
        break;
    }
  }
  EXPECT_EQ(publishes, param.publishes);
  // Outside a publish the reason is a call again
  EXPECT_EQ(state.get_publish_reason(), LightPublishReason::LIGHT_PUBLISH_REASON_CALL);
}

INSTANTIATE_TEST_SUITE_P(LightPublishReason, LightPublishReasonSequence,
                         ::testing::Values(ReasonCase{"CallThatChangesNothing", 0, "nn", "CC"},
                                           ReasonCase{"CallThatChangesNothingWithInterval", 20, "nn", "CC"},
                                           ReasonCase{"TransitionWithoutInterval", 0, "tE", "C"},
                                           ReasonCase{"TransitionWithInterval", 20, "tE", "CSE"},
                                           ReasonCase{"CallDuringIntervalTransition", 20, "tEtnE", "CSECC"},
                                           ReasonCase{"FlashWithoutInterval", 0, "fE", "CF"},
                                           ReasonCase{"FlashWithInterval", 20, "fE", "CSF"},
                                           ReasonCase{"FlashDuringFlash", 0, "ffE", "CCF"},
                                           ReasonCase{"FlashDuringFlashWithInterval", 20, "ffE", "CCSF"},
                                           ReasonCase{"FlashAfterIntervalTransition", 20, "tEfE", "CSECSF"},
                                           ReasonCase{"IntervalTransitionAfterFlash", 20, "fEtE", "CSFCSE"},
                                           // a flash replaced before its end leaves no flash end for what follows
                                           ReasonCase{"TransitionReplacingIntervalFlash", 20, "ftE", "CCSE"},
                                           ReasonCase{"CallReplacingIntervalFlash", 20, "fntE", "CCCSE"},
                                           // the turn-off that ends a move to 0% is a call, not the move's end
                                           ReasonCase{"MoveToDarkWithoutInterval", 0, "mE", "CC"},
                                           ReasonCase{"MoveToDarkWithInterval", 20, "mE", "CSC"}),
                         [](const ::testing::TestParamInfo<ReasonCase> &info) { return info.param.name; });

// An automation run by a step's publish calls the light: that publish is a call, and the listeners after
// the automation see the step again.
TEST(LightPublishReason, CallFromAStepsListenerIsACallAndTheStepComesBack) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_transition_state_publish_interval(20);
  state.setup();
  state.loop();
  state.turn_on().set_brightness(0.2f).set_transition_length(0).perform();
  state.loop();

  bool called = false;
  state.add_remote_values_callback([&state, &called]() {
    if (called || state.get_publish_reason() != LightPublishReason::LIGHT_PUBLISH_REASON_TRANSITION_STEP)
      return;
    called = true;
    // Back to the transition's own target, as an on_state automation might
    state.turn_on().set_brightness(0.8f).set_transition_length(100).perform();
  });
  std::string publishes;
  state.add_remote_values_callback([&publishes, &state]() { publishes += reason_char(state.get_publish_reason()); });

  state.turn_on().set_brightness(0.8f).set_transition_length(100).perform();
  for (int i = 0; i < 100 && !called; i++) {
    delay(5);
    loop_once(state);
  }
  ASSERT_TRUE(called);
  // The start's call, then the nested call, then the step that ran the automation
  EXPECT_EQ(publishes.substr(0, 3), "CCS");
}

}  // namespace

}  // namespace esphome::light::testing
