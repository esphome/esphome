#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>

#include "esphome/components/light/automation.h"
#include "esphome/components/light/base_light_effects.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/core/hal.h"
#include "gamma_table_fixture.h"
#include "light_move_test_helpers.h"

// move_brightness() and move_color_temperature(), which light.move calls, and stop_move(), which light.stop
// calls. The trigger tests record N for on_turn_on, F for on_turn_off and S for on_state, as test_light_triggers.cpp
// does.

namespace esphome::light::testing {

namespace {

class OnOffOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::ON_OFF});
    return traits;
  }
  void write_state(LightState *state) override {}
};

// An interlocked RGBWW light: color or white, not both
class InterlockedRgbwwOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::RGB, ColorMode::COLD_WARM_WHITE});
    traits.set_min_mireds(153.0f);
    traits.set_max_mireds(500.0f);
    return traits;
  }
  void write_state(LightState *state) override {}
};

class CtAndRgbCtOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::COLOR_TEMPERATURE, ColorMode::RGB_COLOR_TEMPERATURE});
    traits.set_min_mireds(153.0f);
    traits.set_max_mireds(500.0f);
    return traits;
  }
  void write_state(LightState *state) override {}
};

// Attaches an on_turn_on, an on_turn_off and an on_state callback that each add their letter to `events`, built like
// the functions codegen generates for each light
class Recorder {
 public:
  explicit Recorder(LightState *state) {
    state->add_remote_values_callback([this, state]() {
      if (internal::change_trigger::entered(this->last_on_, state->remote_values.is_on()))
        this->events += 'N';
      this->events += 'S';
    });
    state->add_target_state_reached_callback([this, state]() {
      if (!state->current_values.is_on())
        this->events += 'F';
    });
  }
  std::string take() {
    std::string events = std::move(this->events);
    this->events.clear();
    return events;
  }
  std::string events;

 protected:
  bool last_on_{false};
};

// How fast the value changes per ms over a short while
float rate(LightState &state, const std::function<float()> &value) {
  const float before = value();
  const uint32_t start = millis();
  delay(40);
  state.loop();
  const float after = value();
  return (after - before) / static_cast<float>(millis() - start);
}

float brightness(LightState &state) { return state.current_values.get_brightness(); }
float mireds(LightState &state) { return state.current_values.get_color_temperature(); }

// A rate of 1 / full_range_ms per ms, give or take the timing
void expect_full_range_in(float rate, float full_range_ms) {
  EXPECT_GT(std::fabs(rate), 0.7f / full_range_ms);
  EXPECT_LT(std::fabs(rate), 1.4f / full_range_ms);
}

}  // namespace

// ---- Brightness ----

TEST(LightMoveActions, UpFromOffTurnsOnAtMinimumAndPublishesOnce) {
  BrightnessOutput output;
  LightState state(&output);
  state.setup();
  state.loop();
  PublishListener listener;
  state.add_remote_values_listener(&listener);

  move_brightness(&state, true, 1000, 0.1f, 0.8f);
  EXPECT_EQ(listener.published, 1);
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 0.8f);
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FLOAT_EQ(brightness(state), 0.1f);
  expect_full_range_in(rate(state, [&]() { return brightness(state); }), 1000.0f);
  finish(state);
  EXPECT_FLOAT_EQ(brightness(state), 0.8f);
}

TEST(LightMoveActions, UpFromBelowTheMinimumStartsAtTheMinimum) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.05f);

  move_brightness(&state, true, 1000, 0.2f, 1.0f);
  EXPECT_FLOAT_EQ(brightness(state), 0.2f);
  state.stop_move();
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 0.2f);
}

TEST(LightMoveActions, DownFromBelowTheMinimumDoesNothing) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.05f);
  state.clear_called();

  move_brightness(&state, false, 1000, 0.2f, 1.0f);
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_FLOAT_EQ(brightness(state), 0.05f);
}

// Stopped at once, the light must not stay on but dark
TEST(LightMoveActions, MoveAtTheStartOfATurnOnStartsAtTheMinimum) {
  for (bool up : {true, false}) {
    SCOPED_TRACE(up);
    BrightnessOutput output;
    LightState state(&output);
    state.loop();
    state.make_call().set_state(true).set_brightness(1.0f).set_transition_length(1000).perform();
    wait_a_little(state);
    ASSERT_TRUE(state.get_shown_values().is_on());
    ASSERT_LT(state.get_shown_values().get_brightness(), 0.1f);

    move_brightness(&state, up, 1000, 0.1f, 1.0f);
    state.stop_move();
    EXPECT_TRUE(state.remote_values.is_on());
    EXPECT_NEAR(state.remote_values.get_brightness(), 0.1f, 0.01f);
  }
}

TEST(LightMoveActions, DownFromOffDoesNothing) {
  BrightnessOutput output;
  LightState state(&output);
  state.setup();
  state.loop();
  state.clear_called();

  move_brightness(&state, false, 1000, 0.1f, 1.0f);
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_FALSE(state.remote_values.is_on());
}

TEST(LightMoveActions, UpWhileFadingOutContinuesFromTheCurrentBrightness) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.8f);
  state.make_call().set_state(false).set_transition_length(1000).perform();
  wait_a_little(state);
  const float fading = brightness(state);
  ASSERT_GT(fading, 0.1f);
  ASSERT_LT(fading, 0.8f);

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(brightness(state), fading);
  // 0.1 ms ago it was fading by 1/1000 per ms: now it rises
  EXPECT_GT(rate(state, [&]() { return brightness(state); }), 0.0f);
}

TEST(LightMoveActions, DownWhileFadingOutDoesNothing) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.8f);
  state.make_call().set_state(false).set_transition_length(1000).perform();
  state.clear_called();

  move_brightness(&state, false, 1000, 0.01f, 1.0f);
  EXPECT_FALSE(state.called_since_clear());
}

TEST(LightMoveActions, AtTheLimitDoesNothing) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.9f);
  state.clear_called();

  move_brightness(&state, true, 1000, 0.1f, 0.9f);
  move_brightness(&state, false, 1000, 0.9f, 1.0f);
  EXPECT_FALSE(state.called_since_clear());
}

TEST(LightMoveActions, OppositeMoveAtItsLimitStopsTheRunningMoveWithoutALoopTick) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 1.0f);

  move_brightness(&state, false, 1000, 0.01f, 1.0f);
  ASSERT_TRUE(state.is_transitioning());
  move_brightness(&state, true, 1000, 0.01f, 1.0f);  // at 100% already
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  delay(40);
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), 1.0f);

  // And the same at the minimum
  turn_on_at(state, 0.01f);
  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  ASSERT_TRUE(state.is_transitioning());
  move_brightness(&state, false, 1000, 0.01f, 1.0f);
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 0.01f);
}

// A fade away from the limit does not go on: the light holds where it is, and light.stop ends the hold
TEST(LightMoveActions, MoveAtItsLimitHoldsATransitionTheOtherWay) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 1.0f);
  state.make_call().set_state(false).set_transition_length(1000).perform();

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  EXPECT_TRUE(state.remote_values.is_on());
  finish(state);
  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_GT(brightness(state), 0.9f);
}

// A fade whose own brightness is already at the limit has nothing for the move to change: it goes on to its target
struct AtLimitFadeCase {
  const char *name;
  std::shared_ptr<LightOutput> (*make_output)();
  void (*start_fade)(LightState &state, float brightness);
  bool up;
  float brightness;
  float min_brightness;
};

static void start_red_to_blue(LightState &state, float brightness) {
  state.make_call()
      .set_state(true)
      .set_brightness(brightness)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
}

static void start_white_fade_with_lit_rgb(LightState &state, float brightness) {
  state.make_call()
      .set_state(true)
      .set_brightness(brightness)
      .set_color_brightness(1.0f)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_cold_white(1.0f)
      .set_warm_white(0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_cold_white(0.0f).set_warm_white(1.0f).set_transition_length(1000).perform();
}

static void start_color_temperature_fade(LightState &state, float brightness) {
  state.make_call()
      .set_state(true)
      .set_brightness(brightness)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_color_temperature(500.0f).set_transition_length(1000).perform();
}

// shared_ptr, as LightOutput has no virtual destructor and unique_ptr would delete through it
static std::shared_ptr<LightOutput> make_rgb() { return std::make_shared<RgbOutput>(); }
static std::shared_ptr<LightOutput> make_rgb_cwww() {
  return std::make_shared<ColdWarmWhiteOutput>(ColorMode::RGB_COLD_WARM_WHITE);
}
static std::shared_ptr<LightOutput> make_ct() {
  return std::make_shared<ColdWarmWhiteOutput>(ColorMode::COLOR_TEMPERATURE);
}
static std::shared_ptr<LightOutput> make_cwww() {
  return std::make_shared<ColdWarmWhiteOutput>(ColorMode::COLD_WARM_WHITE);
}

TEST(LightMoveActions, MoveAtItsLimitLeavesAFadeAtThatLimitAlone) {
  static const AtLimitFadeCase CASES[] = {
      {"rgb up at 100%", make_rgb, start_red_to_blue, true, 1.0f, 0.01f},
      {"rgb down at the minimum", make_rgb, start_red_to_blue, false, 0.1f, 0.1f},
      {"rgb + white up at 100%", make_rgb_cwww, start_white_fade_with_lit_rgb, true, 1.0f, 0.01f},
      {"rgb + white down at the minimum", make_rgb_cwww, start_white_fade_with_lit_rgb, false, 0.1f, 0.1f},
      {"color temperature up at 100%", make_ct, start_color_temperature_fade, true, 1.0f, 0.01f},
      {"color temperature down at the minimum", make_ct, start_color_temperature_fade, false, 0.1f, 0.1f},
      {"cold/warm white up at 100%", make_cwww, start_color_temperature_fade, true, 1.0f, 0.01f},
      {"cold/warm white down at the minimum", make_cwww, start_color_temperature_fade, false, 0.1f, 0.1f},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    auto output = c.make_output();
    LightState state(output.get());
    c.start_fade(state, c.brightness);
    delay(320);
    state.loop();
    ASSERT_TRUE(state.is_transitioning());
    const LightColorValues target = state.remote_values;
    state.clear_called();

    move_brightness(&state, c.up, 1000, c.min_brightness, 1.0f);
    EXPECT_FALSE(state.called_since_clear());
    EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
    finish(state);
    EXPECT_TRUE(state.current_values == target);
  }
}

// A move that takes over a color fade holds the color shown, so light.stop does not jump to the fade's target. A later
// turn-on with only a color comes out at the brightness, as without the move.
TEST(LightMoveActions, StopOfAMoveOverAColorFadeKeepsTheColorShown) {
  RgbOutput output;
  LightState state(&output);
  start_red_to_blue(state, 0.6f);
  delay(500);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  const float red = output.red;
  const float blue = output.blue;
  ASSERT_GT(red, 0.1f);
  ASSERT_GT(blue, 0.1f);

  move_brightness(&state, true, 100000, 0.01f, 1.0f);
  state.loop();
  EXPECT_NEAR(output.red, red, 0.01f);
  EXPECT_NEAR(output.blue, blue, 0.01f);
  wait_a_little(state);
  const float shown_red = output.red;
  const float shown_blue = output.blue;
  state.stop_move();
  state.loop();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_NEAR(output.red, shown_red, 0.001f);
  EXPECT_NEAR(output.blue, shown_blue, 0.001f);
  EXPECT_NEAR(output.red / output.blue, red / blue, 0.01f);

  state.make_call().set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  EXPECT_FLOAT_EQ(state.remote_values.get_color_brightness(), 1.0f);
  EXPECT_FLOAT_EQ(output.red, state.remote_values.get_brightness());
}

// A turn-off keeps the brightness of 100% as its target: that is no fade at the limit, and the color gets back to full
TEST(LightMoveActions, MoveUpOverATurnOffDuringAColorFadeReachesFullColor) {
  RgbOutput output;
  LightState state(&output);
  start_red_to_blue(state, 1.0f);
  delay(500);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  state.make_call().set_state(false).set_transition_length(1000).perform();

  move_brightness(&state, true, 100, 0.01f, 1.0f);
  finish(state);
  state.loop();
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_brightness(), 1.0f);
  EXPECT_NEAR(std::max(output.red, output.blue), 1.0f, 0.01f);
}

// With white channels the brightness is shared: the white is held, and the color steps up to full rather than keep its
// dip in the color brightness
TEST(LightMoveActions, StopOfAMoveOverAColorFadeWithWhiteKeepsTheWhiteShown) {
  ColdWarmWhiteOutput output(ColorMode::RGB_COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.6f)
      .set_color_brightness(1.0f)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_cold_white(1.0f)
      .set_warm_white(0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
  delay(500);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  float red, green, blue, cold, warm;
  state.current_values.as_rgbww(&red, &green, &blue, &cold, &warm);
  ASSERT_GT(red, 0.1f);
  ASSERT_GT(blue, 0.1f);

  move_brightness(&state, true, 100000, 0.01f, 1.0f);
  state.stop_move();
  state.loop();
  EXPECT_FALSE(state.is_transitioning());
  float held_red, held_green, held_blue, held_cold, held_warm;
  state.current_values.as_rgbww(&held_red, &held_green, &held_blue, &held_cold, &held_warm);
  EXPECT_NEAR(held_cold, cold, 0.01f);
  EXPECT_FLOAT_EQ(std::max(held_red, held_blue), 0.6f);
  EXPECT_FLOAT_EQ(state.current_values.get_color_brightness(), 1.0f);
}

// The same for a color temperature move: the mix of colors is held, at full
TEST(LightMoveActions, StopOfAColorTemperatureMoveOverAColorFadeShowsTheFullColor) {
  ColdWarmWhiteOutput output(ColorMode::RGB_COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.6f)
      .set_color_brightness(1.0f)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_cold_white(1.0f)
      .set_warm_white(0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
  delay(500);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  float red, green, blue;
  state.current_values.as_rgb(&red, &green, &blue);
  ASSERT_GT(red, 0.1f);
  ASSERT_GT(blue, 0.1f);

  move_color_temperature(&state, true, 2000);
  delay(500);
  state.loop();
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  float held_red, held_green, held_blue;
  state.current_values.as_rgb(&held_red, &held_green, &held_blue);
  EXPECT_NEAR(held_red / held_blue, red / blue, 0.01f);
  EXPECT_FLOAT_EQ(std::max(held_red, held_blue), 0.6f);
  state.stop_move();
  state.loop();
  EXPECT_FALSE(state.is_transitioning());
  state.current_values.as_rgb(&held_red, &held_green, &held_blue);
  EXPECT_NEAR(held_red / held_blue, red / blue, 0.01f);
  EXPECT_FLOAT_EQ(std::max(held_red, held_blue), 0.6f);
  // Not held in the color brightness, where the next such move would dim it further
  EXPECT_FLOAT_EQ(state.current_values.get_color_brightness(), 1.0f);
}

TEST(LightMoveActions, RepeatedMoveRestartsFromWhereTheLightIsAtTheNewSpeed) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);

  move_brightness(&state, true, 4000, 0.01f, 1.0f);
  wait_a_little(state);
  const float reached = brightness(state);
  ASSERT_GT(reached, 0.2f);
  ASSERT_LT(reached, 0.5f);

  // Same direction, shorter: starts where the light is, not at the target the running move set
  move_brightness(&state, true, 400, 0.01f, 1.0f);
  EXPECT_FLOAT_EQ(brightness(state), reached);
  expect_full_range_in(rate(state, [&]() { return brightness(state); }), 400.0f);

  // The other way, at another speed
  const float up = brightness(state);
  move_brightness(&state, false, 1000, 0.01f, 1.0f);
  EXPECT_FLOAT_EQ(brightness(state), up);
  const float down_rate = rate(state, [&]() { return brightness(state); });
  EXPECT_LT(down_rate, 0.0f);
  expect_full_range_in(down_rate, 1000.0f);
  finish(state);
  EXPECT_FLOAT_EQ(brightness(state), 0.01f);
}

TEST(LightMoveActions, ShortDistanceStillMakesATransition) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.999f);

  // 0.1 ms of a 100 ms range
  move_brightness(&state, true, 100, 0.01f, 1.0f);
  EXPECT_TRUE(state.is_transitioning());
  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
}

TEST(LightMoveActions, StopFreezesTheMove) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  wait_a_little(state);
  const float reached = brightness(state);
  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), reached);
  delay(40);
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), reached);
}

TEST(LightMoveActions, DurationOfZeroOrLessChangesAtOnce) {
  for (int32_t duration : {0, -1, INT32_MIN}) {
    SCOPED_TRACE(duration);
    BrightnessOutput output;
    LightState state(&output);
    turn_on_at(state, 0.2f);

    move_brightness(&state, true, duration, 0.01f, 0.9f);
    EXPECT_FALSE(state.is_transitioning());
    EXPECT_FLOAT_EQ(brightness(state), 0.9f);
  }
}

TEST(LightMoveActions, DurationOfZeroDownToZeroTurnsOffAtOnce) {
  BrightnessOutput output;
  LightState state(&output);
  Recorder recorder(&state);
  state.setup();
  turn_on_at(state, 0.5f);
  recorder.take();

  move_brightness(&state, false, 0, 0.0f, 1.0f);
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FALSE(state.remote_values.is_on());
  EXPECT_FALSE(state.current_values.is_on());
  EXPECT_EQ(recorder.take(), "FS");
}

TEST(LightMoveActions, DurationOfZeroDownToZeroStopsAnEffect) {
  BrightnessOutput output;
  LightState state(&output);
  PulseLightEffect pulse("Pulse");
  pulse.set_transition_on_length(100);
  pulse.set_transition_off_length(100);
  pulse.set_update_interval(200);
  LightEffect *effects[] = {&pulse};
  state.add_effects(effects, 1);
  state.setup();
  state.loop();
  state.make_call().set_state(true).set_brightness(0.5f).set_effect("Pulse").perform();
  state.loop();

  move_brightness(&state, false, 0, 0.0f, 1.0f);
  EXPECT_EQ(state.get_current_effect_index(), 0u);
  EXPECT_FALSE(state.remote_values.is_on());
}

// A light that has never been on has no color mode yet: the move must not fade through a mode change
TEST(LightMoveActions, UpFromAFreshMultiModeLightStartsAtTheMinimum) {
  InterlockedRgbwwOutput output;
  LightState state(&output);
  state.setup();
  state.loop();
  ASSERT_EQ(state.remote_values.get_color_mode(), ColorMode::UNKNOWN);

  move_brightness(&state, true, 1000, 0.1f, 1.0f);
  // transition_state_publish_interval publishes current_values before the first frame
  EXPECT_NE(state.current_values.get_color_mode(), ColorMode::UNKNOWN);
  EXPECT_EQ(state.current_values.get_color_mode(), state.remote_values.get_color_mode());
  wait_a_little(state);
  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_GT(brightness(state) * state.current_values.get_state(), 0.1f);
}

TEST(LightMoveActions, LongestDurationMovesSlowly) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);

  move_brightness(&state, true, INT32_MAX, 0.01f, 1.0f);
  EXPECT_TRUE(state.is_transitioning());
  delay(40);
  state.loop();
  EXPECT_NEAR(brightness(state), 0.2f, 0.001f);
}

TEST(LightMoveActions, NeedsBrightnessControl) {
  OnOffOutput output;
  LightState state(&output);
  state.loop();
  state.clear_called();

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  EXPECT_FALSE(state.called_since_clear());
}

// Starts a 1 s change from RGB to white on an interlocked light and writes it after `wait_ms`
static void start_interlocked_rgb_to_white(LightState &state, uint32_t wait_ms) {
  state.make_call().set_state(true).set_brightness(0.8f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_color_temperature(300.0f).set_transition_length(1000).perform();
  delay(wait_ms);
  state.loop();
}

// The second half of an interlocked RGB to white transition fades the white in: a move that takes over starts at the
// brightness shown, and does not fade the state in on the way
TEST(LightMoveActions, BrightnessMoveDuringTheFadeInOfAnInterlockedTransitionHoldsTheShownBrightness) {
  InterlockedRgbwwOutput output;
  LightState state(&output);
  start_interlocked_rgb_to_white(state, 640);
  const LightColorValues shown = state.get_shown_values();
  ASSERT_EQ(shown.get_color_mode(), ColorMode::COLD_WARM_WHITE);
  ASSERT_GT(shown.get_state(), 0.0f);
  ASSERT_LT(shown.get_state(), 1.0f);
  const float effective = shown.get_brightness() * shown.get_state();

  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  EXPECT_FLOAT_EQ(state.current_values.get_state(), 1.0f);
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), effective);
  wait_a_little(state);
  EXPECT_FLOAT_EQ(state.current_values.get_state(), 1.0f);
  EXPECT_LT(state.current_values.get_brightness(), effective);

  state.stop_move();
  EXPECT_LT(state.remote_values.get_brightness(), effective);
}

// A change of white or of color brightness that runs when the move starts does not go on through the move's call,
// which inherits the target
struct HeldChannelCase {
  const char *name;
  void (*set_up)(LightCall &call);  // at 20%
  void (*raise)(LightCall &call);   // to 100%
  float (*get)(const LightColorValues &values);
};

TEST(LightMoveActions, BrightnessMoveDuringAChannelChangeHoldsTheShownChannel) {
  static const HeldChannelCase CASES[] = {
      {"white", [](LightCall &call) { call.set_white(0.2f).set_color_temperature(300.0f); },
       [](LightCall &call) { call.set_white(1.0f); }, [](const LightColorValues &v) { return v.get_white(); }},
      {"color brightness", [](LightCall &call) { call.set_color_brightness(0.2f).set_rgb(1.0f, 0.0f, 0.0f); },
       [](LightCall &call) { call.set_color_brightness(1.0f); },
       [](const LightColorValues &v) { return v.get_color_brightness(); }},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    ColdWarmWhiteOutput output(ColorMode::RGB_COLOR_TEMPERATURE);
    LightState state(&output);
    auto call = state.make_call();
    call.set_state(true).set_brightness(1.0f).set_transition_length(0);
    c.set_up(call);
    call.perform();
    state.loop();
    auto change = state.make_call();
    change.set_transition_length(1000);
    c.raise(change);
    change.perform();
    wait_a_little(state);
    wait_a_little(state);
    const float shown = c.get(state.get_shown_values());
    ASSERT_GT(shown, 0.2f);
    ASSERT_LT(shown, 1.0f);

    move_brightness(&state, false, 1000, 0.0f, 1.0f);
    ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
    EXPECT_FLOAT_EQ(c.get(state.remote_values), shown);
    state.stop_move();
    EXPECT_FLOAT_EQ(c.get(state.remote_values), shown);
  }
}

// The fade-out half of an interlocked change between RGB and white: the move stays in the mode shown
TEST(LightMoveActions, BrightnessMoveDuringTheFadeOutOfAnInterlockedTransitionStaysInTheShownMode) {
  InterlockedRgbwwOutput output;
  LightState state(&output);
  start_interlocked_rgb_to_white(state, 240);
  const LightColorValues shown = state.get_shown_values();
  ASSERT_EQ(shown.get_color_mode(), ColorMode::RGB);
  ASSERT_EQ(state.remote_values.get_color_mode(), ColorMode::COLD_WARM_WHITE);
  ASSERT_LT(shown.get_state(), 1.0f);
  const float effective = shown.get_brightness() * shown.get_state();

  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  EXPECT_EQ(state.remote_values.get_color_mode(), ColorMode::RGB);
  EXPECT_FLOAT_EQ(state.current_values.get_state(), 1.0f);
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), effective);
  state.stop_move();
  EXPECT_EQ(state.remote_values.get_color_mode(), ColorMode::RGB);
}

// Both modes have color temperature, so only the mode set on the call keeps the shown one
TEST(LightMoveActions, BrightnessMoveDuringAChangeToACompatibleModeStaysInTheShownMode) {
  CtAndRgbCtOutput output;
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.8f)
      .set_color_temperature(300.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call()
      .set_color_mode(ColorMode::RGB_COLOR_TEMPERATURE)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_transition_length(1000)
      .perform();
  wait_a_little(state);
  ASSERT_EQ(state.get_shown_values().get_color_mode(), ColorMode::COLOR_TEMPERATURE);

  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  EXPECT_EQ(state.remote_values.get_color_mode(), ColorMode::COLOR_TEMPERATURE);
}

// ---- Color temperature ----

TEST(LightMoveActions, ColorTemperatureUpIsWarmerAndDownIsColder) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call().set_state(true).set_color_temperature(300.0f).set_transition_length(0).perform();
  state.loop();

  move_color_temperature(&state, true, 1000);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 500.0f);
  finish(state);
  EXPECT_FLOAT_EQ(mireds(state), 500.0f);
  move_color_temperature(&state, false, 100);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 153.0f);
}

TEST(LightMoveActions, ColorTemperatureNeedsALightThatIsOnWithColorTemperature) {
  RgbOutput rgb;
  LightState rgb_state(&rgb);
  turn_on_at(rgb_state, 1.0f);
  rgb_state.clear_called();
  move_color_temperature(&rgb_state, true, 1000);
  EXPECT_FALSE(rgb_state.called_since_clear());

  BrightnessOutput mono;
  LightState mono_state(&mono);
  turn_on_at(mono_state, 1.0f);
  mono_state.clear_called();
  move_color_temperature(&mono_state, true, 1000);
  EXPECT_FALSE(mono_state.called_since_clear());
  EXPECT_FALSE(mono_state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));

  ColdWarmWhiteOutput cwww(ColorMode::COLD_WARM_WHITE);
  LightState off(&cwww);
  off.loop();
  off.clear_called();
  move_color_temperature(&off, true, 1000);
  EXPECT_FALSE(off.called_since_clear());
}

TEST(LightMoveActions, ColorTemperatureStartsInsideTheRange) {
  ColdWarmWhiteOutput output(ColorMode::COLOR_TEMPERATURE);
  LightState state(&output);
  // Nothing set a color temperature yet
  state.make_call().set_state(true).set_transition_length(0).perform();
  state.loop();
  state.current_values.set_color_temperature(0.0f);

  move_color_temperature(&state, true, 1000);
  EXPECT_FLOAT_EQ(mireds(state), 153.0f);
}

TEST(LightMoveActions, ColorTemperatureNotANumberStartsAtTheFarEnd) {
  for (bool up : {true, false}) {
    SCOPED_TRACE(up);
    ColdWarmWhiteOutput output(ColorMode::COLOR_TEMPERATURE);
    LightState state(&output);
    state.make_call().set_state(true).set_transition_length(0).perform();
    state.loop();
    state.current_values.set_color_temperature(NAN);

    move_color_temperature(&state, up, 1000);
    EXPECT_TRUE(state.is_transitioning());
    EXPECT_FLOAT_EQ(mireds(state), up ? 153.0f : 500.0f);
    EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), up ? 500.0f : 153.0f);
  }
}

TEST(LightMoveActions, ColorTemperatureNeedsAFiniteRangeAboveZero) {
  const float ranges[][2] = {{500.0f, 153.0f},   {153.0f, 153.0f},    {NAN, 500.0f},  {153.0f, NAN},
                             {153.0f, INFINITY}, {-INFINITY, 500.0f}, {0.0f, 500.0f}, {-5.0f, 500.0f}};
  for (const auto &range : ranges) {
    SCOPED_TRACE(range[0]);
    SCOPED_TRACE(range[1]);
    ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE, range[0], range[1]);
    LightState state(&output);
    state.make_call().set_state(true).set_transition_length(0).perform();
    state.loop();
    state.clear_called();

    move_color_temperature(&state, true, 1000);
    move_color_temperature(&state, false, 1000);
    EXPECT_FALSE(state.called_since_clear());
    EXPECT_FALSE(state.is_transitioning());
  }
}

TEST(LightMoveActions, ColorTemperatureStartsFromChannelsSetDirectly) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call().set_state(true).set_color_temperature(153.0f).set_transition_length(0).perform();
  state.loop();
  // The channels now say warm, the stored color temperature still says cold
  state.make_call().set_cold_white(0.0f).set_warm_white(1.0f).set_transition_length(0).perform();
  state.loop();
  ASSERT_FLOAT_EQ(state.current_values.get_color_temperature(), 153.0f);

  state.clear_called();
  move_color_temperature(&state, true, 1000);  // at the warm end already
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_FALSE(state.is_transitioning());

  move_color_temperature(&state, false, 1000);
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FLOAT_EQ(mireds(state), 500.0f);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 153.0f);
}

TEST(LightMoveActions, ColorTemperatureStartsFromAMixOfChannelsSetDirectly) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call().set_state(true).set_color_temperature(153.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_cold_white(1.0f).set_warm_white(0.5f).set_transition_length(0).perform();
  state.loop();

  move_color_temperature(&state, true, 1000);
  // Warm share 1/3 of the range
  EXPECT_NEAR(mireds(state), 153.0f + 347.0f / 3.0f, 0.01f);
}

TEST(LightMoveActions, ColorTemperatureFallsBackToTheStoredOneWithDarkChannels) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call().set_state(true).set_color_temperature(300.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_cold_white(0.0f).set_warm_white(0.0f).set_transition_length(0).perform();
  state.loop();

  move_color_temperature(&state, true, 1000);
  EXPECT_FLOAT_EQ(mireds(state), 300.0f);
}

TEST(LightMoveActions, RepeatedColorTemperatureMoveRestartsFromWhereTheLightIsAtTheNewSpeed) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call().set_state(true).set_color_temperature(200.0f).set_transition_length(0).perform();
  state.loop();

  move_color_temperature(&state, true, 4000);
  wait_a_little(state);
  const float reached = mireds(state);
  ASSERT_GT(reached, 200.0f);

  move_color_temperature(&state, true, 400);
  EXPECT_FLOAT_EQ(mireds(state), reached);
  expect_full_range_in(rate(state, [&]() { return mireds(state); }) / 347.0f, 400.0f);

  move_color_temperature(&state, false, 1000);
  const float down_rate = rate(state, [&]() { return mireds(state); }) / 347.0f;
  EXPECT_LT(down_rate, 0.0f);
  expect_full_range_in(down_rate, 1000.0f);
}

TEST(LightMoveActions, OppositeColorTemperatureMoveAtItsLimitStopsTheRunningMoveWithoutALoopTick) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call().set_state(true).set_color_temperature(500.0f).set_transition_length(0).perform();
  state.loop();

  move_color_temperature(&state, false, 1000);
  ASSERT_TRUE(state.is_transitioning());
  move_color_temperature(&state, true, 1000);  // at the warm end already
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 500.0f);
  delay(40);
  state.loop();
  EXPECT_FLOAT_EQ(mireds(state), 500.0f);
}

TEST(LightMoveActions, ColdWarmWhiteChannelsFollowTheColorTemperatureAndStop) {
  for (ColorMode mode : {ColorMode::COLD_WARM_WHITE, ColorMode::RGB_COLD_WARM_WHITE}) {
    SCOPED_TRACE(static_cast<int>(mode));
    ColdWarmWhiteOutput output(mode);
    LightState state(&output);
    state.make_call().set_state(true).set_color_temperature(153.0f).set_transition_length(0).perform();
    state.loop();

    move_color_temperature(&state, true, 1000);
    wait_a_little(state);
    wait_a_little(state);
    // A straight line between the channels would dim them both on the way
    EXPECT_GT(std::max(output.cold, output.warm), 0.99f);
    EXPECT_GT(output.warm, 0.0f);
    EXPECT_GT(output.cold, 0.0f);

    state.stop_move();
    state.loop();
    const float cold = output.cold;
    const float warm = output.warm;
    EXPECT_GT(std::max(cold, warm), 0.99f);
    EXPECT_FLOAT_EQ(state.remote_values.get_cold_white(), state.current_values.get_cold_white());
    delay(40);
    state.loop();
    EXPECT_FLOAT_EQ(output.cold, cold);
    EXPECT_FLOAT_EQ(output.warm, warm);
  }
}

// ---- Taking over and timing ----

// The move of 1 ms is over before loop() applies its end; a move the other way at once must not go on to the end
TEST(LightMoveActions, MoveBackAfterTheTimeIsUpBeforeTheNextLoopDoesNotDim) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 1.0f);

  move_brightness(&state, false, 1, 0.01f, 1.0f);
  ASSERT_TRUE(state.is_transitioning());
  delay(3);
  move_brightness(&state, true, 1000, 0.01f, 1.0f);  // up, and the light is shown at 100%
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), 1.0f);
  EXPECT_TRUE(state.current_values.is_on());
}

// At the limit of one attribute, a move of the other goes on
TEST(LightMoveActions, BrightnessLimitDoesNotStopAColorTemperatureMove) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(1.0f)
      .set_color_temperature(200.0f)
      .set_transition_length(0)
      .perform();
  state.loop();

  move_color_temperature(&state, true, 1000);
  ASSERT_TRUE(state.is_transitioning());
  move_brightness(&state, true, 1000, 0.01f, 1.0f);  // at 100% already
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 500.0f);
}

TEST(LightMoveActions, ColorTemperatureLimitDoesNotStopABrightnessMove) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.5f)
      .set_color_temperature(500.0f)
      .set_transition_length(0)
      .perform();
  state.loop();

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  ASSERT_TRUE(state.is_transitioning());
  move_color_temperature(&state, true, 1000);  // at the warm end already
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
}

// The color temperature move holds the brightness where it is shown, not at the 0% a brightness move runs to
TEST(LightMoveActions, ColorTemperatureMoveDuringABrightnessMoveToZeroHoldsTheBrightness) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.6f)
      .set_color_temperature(200.0f)
      .set_transition_length(0)
      .perform();
  state.loop();

  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  wait_a_little(state);
  const float shown = brightness(state);
  ASSERT_GT(shown, 0.0f);
  ASSERT_LT(shown, 0.6f);

  move_color_temperature(&state, true, 20);
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), shown);
  EXPECT_FLOAT_EQ(brightness(state), shown);
  finish(state);
  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(brightness(state), shown);
  EXPECT_FLOAT_EQ(mireds(state), 500.0f);
}

// Channels set directly, below full, keep their scale through the move: the output of the first frame is the output
// before it, with a real gamma table too, and the end is at that scale as well
TEST(LightMoveActions, ColorTemperatureMoveFromDimChannelsKeepsTheOutputOnTheFirstFrame) {
  struct Variant {
    const char *name;
    const GammaTable *gamma_table;
    bool constant_brightness;
  };
  const Variant variants[] = {
      {"linear", nullptr, false},
      {"gamma", &production_gamma_table(), false},
      {"linear, constant brightness", nullptr, true},
      {"gamma, constant brightness", &production_gamma_table(), true},
  };
  for (const Variant &variant : variants) {
    SCOPED_TRACE(variant.name);
    ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE, 153.0f, 500.0f, variant.constant_brightness);
    LightState state(&output);
    state.set_gamma_table(variant.gamma_table);
    state.make_call()
        .set_state(true)
        .set_brightness(0.1f)
        .set_cold_white(0.1f)
        .set_warm_white(0.1f)
        .set_transition_length(0)
        .perform();
    state.loop();
    const float cold = output.cold;
    const float warm = output.warm;
    ASSERT_GT(cold, 0.0f);

    move_color_temperature(&state, true, 1000000);
    state.loop();
    EXPECT_NEAR(output.cold, cold, 0.01f * cold);
    EXPECT_NEAR(output.warm, warm, 0.01f * warm);

    move_color_temperature(&state, true, 20);
    finish(state);
    EXPECT_FLOAT_EQ(state.current_values.get_cold_white(), state.remote_values.get_cold_white());
    EXPECT_FLOAT_EQ(state.current_values.get_warm_white(), state.remote_values.get_warm_white());
    EXPECT_FLOAT_EQ(std::max(state.current_values.get_cold_white(), state.current_values.get_warm_white()), 0.1f);
    EXPECT_FLOAT_EQ(state.current_values.get_color_temperature(), 500.0f);
  }
}

TEST(LightMoveActions, ColorTemperatureMoveFromDarkChannelsStaysDark) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.set_gamma_table(&production_gamma_table());
  state.make_call()
      .set_state(true)
      .set_brightness(0.6f)
      .set_cold_white(0.0f)
      .set_warm_white(0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();

  move_color_temperature(&state, true, 1000000);
  state.loop();
  EXPECT_FLOAT_EQ(output.cold, 0.0f);
  EXPECT_FLOAT_EQ(output.warm, 0.0f);
  EXPECT_FLOAT_EQ(brightness(state), 0.6f);
  state.stop_move();
  state.loop();
  EXPECT_FLOAT_EQ(output.cold, 0.0f);
  EXPECT_FLOAT_EQ(output.warm, 0.0f);
}

// The scale is in the channels a stop replays, and the color temperature of such channels is the one the move reached
TEST(LightMoveActions, StopOfAColorTemperatureMoveFromDimChannelsKeepsScaleAndColorTemperature) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.set_gamma_table(&production_gamma_table());
  state.make_call()
      .set_state(true)
      .set_brightness(0.8f)
      .set_cold_white(0.3f)
      .set_warm_white(0.1f)
      .set_transition_length(0)
      .perform();
  state.loop();

  move_color_temperature(&state, true, 1000);
  wait_a_little(state);
  const float reached = mireds(state);
  state.stop_move();
  state.loop();
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), reached);
  EXPECT_FLOAT_EQ(std::max(state.current_values.get_cold_white(), state.current_values.get_warm_white()), 0.3f);
  EXPECT_FLOAT_EQ(state.get_shown_color_temperature(state.current_values, 153.0f, 500.0f), reached);

  // A move from there starts where the light is
  move_color_temperature(&state, false, 1000000);
  EXPECT_FLOAT_EQ(mireds(state), reached);
  state.loop();
  EXPECT_NEAR(std::max(state.current_values.get_cold_white(), state.current_values.get_warm_white()), 0.3f, 1e-6f);
}

// A turn-on that no loop() has applied yet is not a light that is on: a move of color temperature does nothing, and a
// move of brightness does not hold a color temperature
TEST(LightMoveActions, MovesDuringAPendingTurnOnDoNotRampTheTurnOn) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.8f)
      .set_color_temperature(200.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_state(false).set_transition_length(0).perform();
  state.loop();
  ASSERT_FALSE(state.current_values.is_on());

  state.make_call().set_state(true).set_brightness(0.2f).set_transition_length(1000).perform();
  ASSERT_TRUE(state.remote_values.is_on());
  ASSERT_FALSE(state.get_shown_values().is_on());
  state.clear_called();
  move_color_temperature(&state, true, 1000);
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 0.2f);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 200.0f);
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 200.0f);
}

// A brightness move that takes over a normal transition to a warm target holds the channels where they are shown: the
// transition does not go on under the move, and the stop does not jump to its target. The light is at about 50% / 50%
// halfway.
TEST(LightMoveActions, BrightnessMoveOverAColorTemperatureTransitionDoesNotJumpAtTheEnd) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.5f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_color_temperature(500.0f).set_transition_length(1000).perform();
  delay(320);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  const LightColorValues shown = state.get_shown_values();
  ASSERT_GT(shown.get_warm_white(), 0.0f);
  ASSERT_GT(shown.get_cold_white(), 0.0f);

  move_brightness(&state, true, 2000, 0.01f, 1.0f);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  // The dip of both channels halfway goes into the brightness: the output is the same, and the light can get to full
  const LightColorValues held = state.current_values;
  EXPECT_FLOAT_EQ(std::max(held.get_cold_white(), held.get_warm_white()), 1.0f);
  EXPECT_FLOAT_EQ(held.get_brightness() * held.get_cold_white(), shown.get_brightness() * shown.get_cold_white());
  EXPECT_FLOAT_EQ(held.get_brightness() * held.get_warm_white(), shown.get_brightness() * shown.get_warm_white());
  // Held where shown: remote_values is no longer the target of the transition
  EXPECT_FLOAT_EQ(state.remote_values.get_cold_white(), held.get_cold_white());
  EXPECT_FLOAT_EQ(state.remote_values.get_warm_white(), held.get_warm_white());
  for (int i = 0; i < 5; i++)
    wait_a_little(state);
  ASSERT_TRUE(state.is_transitioning());
  // The channels stay, and only the brightness changes the output
  EXPECT_NEAR(output.warm / output.cold, held.get_warm_white() / held.get_cold_white(), 0.01f);
  EXPECT_FLOAT_EQ(state.current_values.get_cold_white(), held.get_cold_white());
  EXPECT_FLOAT_EQ(state.current_values.get_warm_white(), held.get_warm_white());

  state.stop_move();
  state.loop();
  EXPECT_FLOAT_EQ(state.current_values.get_cold_white(), held.get_cold_white());
  EXPECT_FLOAT_EQ(state.current_values.get_warm_white(), held.get_warm_white());
  EXPECT_FLOAT_EQ(state.remote_values.get_cold_white(), held.get_cold_white());
  EXPECT_FLOAT_EQ(state.remote_values.get_warm_white(), held.get_warm_white());

  move_brightness(&state, true, 100, 0.01f, 1.0f);
  finish(state);
  EXPECT_FLOAT_EQ(std::max(output.cold, output.warm), 1.0f);
}

// With RGB lit too, the brightness is shared: RGB stays as it is, and the white channels get back to full by the end
TEST(LightMoveActions, BrightnessMoveOverAColorTemperatureTransitionKeepsLitRgb) {
  for (const bool rgb_lit : {true, false}) {
    SCOPED_TRACE(rgb_lit);
    ColdWarmWhiteOutput output(ColorMode::RGB_COLD_WARM_WHITE);
    LightState state(&output);
    state.make_call()
        .set_state(true)
        .set_brightness(0.5f)
        .set_color_brightness(rgb_lit ? 1.0f : 0.0f)
        .set_rgb(1.0f, 0.0f, 0.0f)
        .set_cold_white(1.0f)
        .set_warm_white(0.0f)
        .set_transition_length(0)
        .perform();
    state.loop();
    state.make_call().set_cold_white(0.0f).set_warm_white(1.0f).set_transition_length(1000).perform();
    delay(320);
    state.loop();
    ASSERT_TRUE(state.is_transitioning());
    const LightColorValues shown = state.get_shown_values();
    const float dip = std::max(shown.get_cold_white(), shown.get_warm_white());
    ASSERT_LT(dip, 0.9f);

    move_brightness(&state, true, 2000, 0.01f, 1.0f);
    const LightColorValues held = state.current_values;
    EXPECT_FLOAT_EQ(held.get_brightness(), rgb_lit ? 0.5f : 0.5f * dip);
    EXPECT_FLOAT_EQ(held.get_brightness() * held.get_cold_white(), shown.get_brightness() * shown.get_cold_white());
    EXPECT_FLOAT_EQ(held.get_brightness() * held.get_warm_white(), shown.get_brightness() * shown.get_warm_white());
    finish(state);
    EXPECT_FLOAT_EQ(std::max(output.cold, output.warm), 1.0f);
  }
}

// A stop holds the white channels where the move has brought them so far, with RGB lit too: they do not jump to the
// full level the move was taking them to
struct StopDuringWhiteRecoveryCase {
  const char *name;
  void (*start_fade)(LightState &state, float brightness);
};

static void start_rgbww_color_temperature_fade_with_lit_rgb(LightState &state, float brightness) {
  state.make_call()
      .set_state(true)
      .set_brightness(brightness)
      .set_color_brightness(1.0f)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_color_temperature(500.0f).set_transition_length(1000).perform();
}

static void start_white_fade_with_dark_rgb(LightState &state, float brightness) {
  state.make_call()
      .set_state(true)
      .set_brightness(brightness)
      .set_color_brightness(0.0f)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_cold_white(1.0f)
      .set_warm_white(0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_cold_white(0.0f).set_warm_white(1.0f).set_transition_length(1000).perform();
}

TEST(LightMoveActions, StopOfABrightnessMoveOverAWhiteFadeHoldsTheWhiteChannels) {
  static const StopDuringWhiteRecoveryCase CASES[] = {
      {"color temperature fade, rgb lit", start_rgbww_color_temperature_fade_with_lit_rgb},
      {"channel fade, rgb lit", start_white_fade_with_lit_rgb},
      {"channel fade, rgb dark", start_white_fade_with_dark_rgb},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    ColdWarmWhiteOutput output(ColorMode::RGB_COLD_WARM_WHITE);
    LightState state(&output);
    c.start_fade(state, 0.5f);
    delay(320);
    state.loop();
    ASSERT_TRUE(state.is_transitioning());
    ASSERT_LT(std::max(state.get_shown_values().get_cold_white(), state.get_shown_values().get_warm_white()), 0.9f);

    move_brightness(&state, true, 4000, 0.01f, 1.0f);
    for (int i = 0; i < 5; i++)
      wait_a_little(state);
    ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
    const float cold = output.cold;
    const float warm = output.warm;
    ASSERT_LT(std::max(cold, warm), 0.9f);

    state.stop_move();
    state.loop();
    EXPECT_NEAR(output.cold, cold, 0.02f);
    EXPECT_NEAR(output.warm, warm, 0.02f);
    EXPECT_FALSE(state.is_transitioning());
  }
}

// Between two color temperatures the stored one is not what the channels show, with a gamma table
TEST(LightMoveActions, BrightnessMoveOverAColorTemperatureTransitionKeepsTheColorTemperatureShown) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.set_gamma_table(&production_gamma_table());
  state.make_call().set_state(true).set_color_temperature(153.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_color_temperature(500.0f).set_transition_length(1000).perform();
  for (int i = 0; i < 8; i++)
    delay(40);
  state.loop();
  const LightColorValues shown = state.get_shown_values();
  const float mireds = state.get_shown_color_temperature(shown, 153.0f, 500.0f);
  ASSERT_GT(std::fabs(mireds - shown.get_color_temperature()), 5.0f);

  move_brightness(&state, false, 2000, 0.01f, 1.0f);
  EXPECT_NEAR(state.remote_values.get_color_temperature(), mireds, 0.5f);
}

// An interlocked light that still shows its color, on its way to white, is not a light with a color temperature yet
TEST(LightMoveActions, ColorTemperatureMoveDuringAnRgbToWhiteTransitionDoesNothing) {
  InterlockedRgbwwOutput output;
  LightState state(&output);
  state.make_call().set_state(true).set_brightness(0.5f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_color_temperature(300.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  ASSERT_EQ(state.remote_values.get_color_mode(), ColorMode::COLD_WARM_WHITE);
  ASSERT_EQ(state.get_shown_values().get_color_mode(), ColorMode::RGB);

  state.clear_called();
  move_color_temperature(&state, true, 1000);
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 300.0f);

  state.make_call().set_color_temperature(300.0f).set_transition_length(20).perform();
  finish(state);
  move_color_temperature(&state, true, 1000);
  EXPECT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 500.0f);
}

// The second half of an interlocked RGB to white transition fades the white in: a move that takes over holds the
// brightness shown, not the brightness the fade is going to
TEST(LightMoveActions, ColorTemperatureMoveDuringTheFadeInOfAnInterlockedTransitionHoldsTheShownBrightness) {
  InterlockedRgbwwOutput output;
  LightState state(&output);
  state.make_call().set_state(true).set_brightness(0.8f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_color_temperature(300.0f).set_transition_length(1000).perform();
  for (int i = 0; i < 16; i++)
    delay(40);
  state.loop();
  const LightColorValues shown = state.get_shown_values();
  ASSERT_EQ(shown.get_color_mode(), ColorMode::COLD_WARM_WHITE);
  ASSERT_GT(shown.get_state(), 0.0f);
  ASSERT_LT(shown.get_state(), 1.0f);

  move_color_temperature(&state, true, 1000);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  EXPECT_FLOAT_EQ(state.current_values.get_state(), 1.0f);
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), shown.get_brightness() * shown.get_state());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), shown.get_brightness() * shown.get_state());

  state.stop_move();
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), shown.get_brightness() * shown.get_state());
}

// The mode shown still has color temperature while it fades out, so the move takes over and stays in it
TEST(LightMoveActions, ColorTemperatureMoveDuringTheFadeOutOfAModeChangeStaysInTheShownMode) {
  for (float level : {1.0f, 0.5f}) {
    SCOPED_TRACE(level);
    InterlockedRgbwwOutput output;
    LightState state(&output);
    state.make_call()
        .set_state(true)
        .set_brightness(0.8f)
        .set_cold_white(level)
        .set_warm_white(level)
        .set_transition_length(0)
        .perform();
    state.loop();
    state.make_call().set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(1000).perform();
    for (int i = 0; i < 6; i++)
      delay(40);
    state.loop();
    const LightColorValues shown = state.get_shown_values();
    ASSERT_EQ(shown.get_color_mode(), ColorMode::COLD_WARM_WHITE);
    ASSERT_EQ(state.remote_values.get_color_mode(), ColorMode::RGB);
    ASSERT_LT(shown.get_state(), 1.0f);

    move_color_temperature(&state, true, 1000);
    ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
    EXPECT_EQ(state.remote_values.get_color_mode(), ColorMode::COLD_WARM_WHITE);
    EXPECT_FLOAT_EQ(state.remote_values.get_warm_white(), level);
    EXPECT_FLOAT_EQ(state.current_values.get_state(), 1.0f);
    EXPECT_FLOAT_EQ(state.current_values.get_brightness(), shown.get_brightness() * shown.get_state());
    wait_a_little(state);
    state.stop_move();
    EXPECT_EQ(state.remote_values.get_color_mode(), ColorMode::COLD_WARM_WHITE);
    EXPECT_FLOAT_EQ(std::max(state.remote_values.get_cold_white(), state.remote_values.get_warm_white()), level);
  }
}

// Both modes have color temperature, so only the mode set on the call keeps the shown one
TEST(LightMoveActions, ColorTemperatureMoveDuringAChangeToACompatibleModeStaysInTheShownMode) {
  CtAndRgbCtOutput output;
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.8f)
      .set_color_temperature(300.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call()
      .set_color_mode(ColorMode::RGB_COLOR_TEMPERATURE)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_transition_length(1000)
      .perform();
  wait_a_little(state);
  ASSERT_EQ(state.get_shown_values().get_color_mode(), ColorMode::COLOR_TEMPERATURE);

  move_color_temperature(&state, true, 1000);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  EXPECT_EQ(state.remote_values.get_color_mode(), ColorMode::COLOR_TEMPERATURE);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 500.0f);
}

// A change of white or of color brightness that runs when the move starts does not go on through the move's call,
// which inherits the target
TEST(LightMoveActions, ColorTemperatureMoveDuringALevelChangeHoldsTheShownLevel) {
  struct Level {
    const char *name;
    LightCall &(LightCall::*set)(float);
    float (LightColorValues::*get)() const;
  };
  static constexpr Level LEVELS[] = {
      {"white", &LightCall::set_white, &LightColorValues::get_white},
      {"color brightness", &LightCall::set_color_brightness, &LightColorValues::get_color_brightness},
  };
  for (const Level &level : LEVELS) {
    SCOPED_TRACE(level.name);
    ColdWarmWhiteOutput output(ColorMode::RGB_COLOR_TEMPERATURE);
    LightState state(&output);
    auto call = state.make_call();
    call.set_state(true).set_brightness(1.0f).set_rgb(1.0f, 0.0f, 0.0f).set_color_temperature(300.0f);
    (call.*level.set)(0.2f).set_transition_length(0).perform();
    state.loop();
    auto change = state.make_call();
    (change.*level.set)(1.0f).set_transition_length(1000).perform();
    wait_a_little(state);
    wait_a_little(state);
    const float shown = (state.get_shown_values().*level.get)();
    ASSERT_GT(shown, 0.2f);
    ASSERT_LT(shown, 1.0f);

    move_color_temperature(&state, true, 1000);
    ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
    EXPECT_FLOAT_EQ((state.remote_values.*level.get)(), shown);
    state.stop_move();
    EXPECT_FLOAT_EQ((state.remote_values.*level.get)(), shown);
  }
}

// A brightness move that starts during a color temperature move holds the color temperature where it is shown
TEST(LightMoveActions, BrightnessMoveDuringAColorTemperatureMoveHoldsTheColorTemperature) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.5f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();

  move_color_temperature(&state, true, 1000);
  wait_a_little(state);
  const float shown = mireds(state);
  ASSERT_GT(shown, 153.0f);
  ASSERT_LT(shown, 500.0f);

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), shown);
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  wait_a_little(state);
  EXPECT_FLOAT_EQ(mireds(state), shown);
  state.stop_move();
  state.loop();
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), shown);
  EXPECT_FLOAT_EQ(mireds(state), shown);
}

// cwww and rgbww lights may leave out the temperatures of their channels: both limits are 0 then
TEST(LightMoveActions, BrightnessMoveWithoutAColorTemperatureRangeKeepsTheStoredOne) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE, 0.0f, 0.0f);
  LightState state(&output);
  LightColorValues values;
  values.set_color_mode(ColorMode::COLD_WARM_WHITE);
  values.set_color_temperature(300.0f);
  values.set_cold_white(0.5f);
  values.set_warm_white(0.5f);
  EXPECT_FLOAT_EQ(state.get_shown_color_temperature(values, 0.0f, 0.0f), 300.0f);

  state.make_call()
      .set_state(true)
      .set_brightness(0.5f)
      .set_cold_white(1.0f)
      .set_warm_white(0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_cold_white(0.0f).set_warm_white(1.0f).set_transition_length(1000).perform();
  delay(320);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  finish(state);
  EXPECT_FLOAT_EQ(std::max(output.cold, output.warm), 1.0f);
}

// Move and stop in one loop pass, halfway through a fade that dims both channels
TEST(LightMoveActions, ColorTemperatureMoveStoppedBeforeItsFirstFrameDoesNotKeepTheDip) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(1.0f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_color_temperature(500.0f).set_transition_length(1000).perform();
  delay(480);
  state.loop();
  const LightColorValues shown = state.get_shown_values();
  ASSERT_LT(std::max(shown.get_cold_white(), shown.get_warm_white()), 0.9f);

  move_color_temperature(&state, true, 2000);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  state.stop_move();
  state.loop();
  EXPECT_FLOAT_EQ(state.get_channel_scale(), 1.0f);
  EXPECT_FLOAT_EQ(std::max(output.cold, output.warm), 1.0f);
}

// ---- Triggers ----

TEST(LightMoveActions, TriggersFromOffAreOnTurnOnAndOnStateOnce) {
  BrightnessOutput output;
  LightState state(&output);
  Recorder recorder(&state);
  state.setup();
  state.loop();
  recorder.take();

  move_brightness(&state, true, 50, 0.1f, 1.0f);
  EXPECT_EQ(recorder.take(), "NS");
  finish(state);
  EXPECT_EQ(recorder.take(), "");
}

TEST(LightMoveActions, TriggersOfAStopAreOnState) {
  BrightnessOutput output;
  LightState state(&output);
  Recorder recorder(&state);
  state.setup();
  state.loop();
  move_brightness(&state, true, 1000, 0.1f, 1.0f);
  recorder.take();
  delay(40);
  state.loop();

  state.stop_move();
  EXPECT_EQ(recorder.take(), "S");
}

TEST(LightMoveActions, TriggersOfAMoveDownToZeroTurnOffAtTheEnd) {
  BrightnessOutput output;
  LightState state(&output);
  Recorder recorder(&state);
  state.setup();
  turn_on_at(state, 0.5f);
  recorder.take();

  move_brightness(&state, false, 100, 0.0f, 1.0f);
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 0.0f);
  EXPECT_EQ(recorder.take(), "S");
  finish(state);
  EXPECT_FALSE(state.remote_values.is_on());
  EXPECT_EQ(recorder.take(), "FS");
}

TEST(LightMoveActions, TriggersOfAStopAtZeroAfterTheTimeIsUpTurnOff) {
  BrightnessOutput output;
  LightState state(&output);
  Recorder recorder(&state);
  state.setup();
  turn_on_at(state, 0.0f);
  recorder.take();

  move_brightness(&state, true, 1, 0.0f, 1.0f);
  ASSERT_TRUE(state.is_transitioning());
  recorder.take();
  delay(3);
  state.stop_move();  // before the loop() that would apply the end, from 0% where the light is shown
  EXPECT_FALSE(state.remote_values.is_on());
  EXPECT_EQ(recorder.take(), "FS");
  state.loop();
  EXPECT_FALSE(state.current_values.is_on());
  EXPECT_EQ(recorder.take(), "");
}

TEST(LightMoveActions, TriggersOfAStopBeforeZeroLeaveTheLightOn) {
  BrightnessOutput output;
  LightState state(&output);
  Recorder recorder(&state);
  state.setup();
  turn_on_at(state, 0.5f);
  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  recorder.take();
  delay(40);
  state.loop();

  state.stop_move();
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_EQ(recorder.take(), "S");
  state.loop();
  EXPECT_EQ(recorder.take(), "");
}

TEST(LightMoveActions, UpFromOffWithAMinimumOfZeroTurnsOn) {
  BrightnessOutput output;
  LightState state(&output);
  Recorder recorder(&state);
  state.setup();
  state.loop();
  recorder.take();

  move_brightness(&state, true, 1000, 0.0f, 1.0f);
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_EQ(recorder.take(), "NS");
  EXPECT_FLOAT_EQ(brightness(state), 0.0f);
  expect_full_range_in(rate(state, [&]() { return brightness(state); }), 1000.0f);
}

// ---- Saving ----

namespace {

struct Restored {
  bool restored{false};
  bool on{false};
  float brightness{-1.0f};
  float cold_white{-1.0f};
  float warm_white{-1.0f};
};
Restored &restored_values() {
  static Restored values;
  return values;
}

void record_restored(LightStateRTCState &state, bool restored) {
  restored_values() = {restored, state.state, state.brightness, state.cold_white, state.warm_white};
}

// What a light with the same preference key restores
Restored restore() {
  restored_values() = {};
  BrightnessOutput output;
  LightState state(&output);
  state.set_save_enabled(true);
  state.set_state_callback(record_restored);
  state.setup();
  return restored_values();
}

Restored restore_cold_warm_white() {
  restored_values() = {};
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.set_save_enabled(true);
  state.set_state_callback(record_restored);
  state.setup();
  return restored_values();
}

}  // namespace

TEST(LightMoveActions, MoveToZeroIsNotSavedAtTheStart) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_save_enabled(true);
  state.setup();
  turn_on_at(state, 0.5f);

  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  ASSERT_TRUE(state.remote_values.is_on());
  ASSERT_FLOAT_EQ(state.remote_values.get_brightness(), 0.0f);
  // A reset now restores the light as it was, not on at 0%, which restores as on at 100%
  const Restored restored = restore();
  EXPECT_TRUE(restored.restored);
  EXPECT_TRUE(restored.on);
  EXPECT_FLOAT_EQ(restored.brightness, 0.5f);
}

TEST(LightMoveActions, MoveToZeroIsSavedWhenItEnds) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_save_enabled(true);
  state.setup();
  turn_on_at(state, 0.5f);

  move_brightness(&state, false, 100, 0.0f, 1.0f);
  finish(state);
  const Restored restored = restore();
  EXPECT_TRUE(restored.restored);
  EXPECT_FALSE(restored.on);
}

TEST(LightMoveActions, StopOfAMoveToZeroSavesWhereTheLightIs) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_save_enabled(true);
  state.setup();
  turn_on_at(state, 0.5f);

  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  wait_a_little(state);
  state.stop_move();
  const Restored restored = restore();
  EXPECT_TRUE(restored.on);
  EXPECT_FLOAT_EQ(restored.brightness, brightness(state));
  EXPECT_LT(restored.brightness, 0.5f);
}

// The light is off at 0%, not at the 100% the move was heading for, and that is what is saved
TEST(LightMoveActions, StopAtZeroAfterTheTimeIsUpPublishesAndSavesOffAtZero) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_save_enabled(true);
  state.setup();
  turn_on_at(state, 0.0f);

  move_brightness(&state, true, 1, 0.0f, 1.0f);
  ASSERT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  delay(3);
  state.stop_move();
  EXPECT_FALSE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 0.0f);
  const Restored restored = restore();
  EXPECT_FALSE(restored.on);
  EXPECT_FLOAT_EQ(restored.brightness, 0.0f);

  // A plain turn-on from brightness 0 goes to 100%: LightCall makes the light visible
  state.make_call().set_state(true).set_transition_length(0).perform();
  state.loop();
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
}

TEST(LightMoveActions, MoveToAnotherLimitIsSavedAtTheStart) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_save_enabled(true);
  state.setup();
  turn_on_at(state, 0.5f);

  move_brightness(&state, true, 1000, 0.0f, 0.9f);
  const Restored restored = restore();
  EXPECT_FLOAT_EQ(restored.brightness, 0.9f);
}

// A color temperature move that starts halfway through a normal transition: the dip of its channels, (0.5, 0.5), is not
// a scale to keep. The channels end at full, and that is what is saved.
TEST(LightMoveActions, ColorTemperatureMoveDuringANormalTransitionEndsAtFullChannels) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.set_save_enabled(true);
  state.setup();
  state.make_call()
      .set_state(true)
      .set_brightness(1.0f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_color_temperature(500.0f).set_transition_length(1000).perform();
  for (int i = 0; i < 13; i++)
    delay(40);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  ASSERT_LT(std::max(state.get_shown_values().get_cold_white(), state.get_shown_values().get_warm_white()), 0.7f);

  move_color_temperature(&state, false, 100);  // back toward cold
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  EXPECT_FLOAT_EQ(std::max(state.remote_values.get_cold_white(), state.remote_values.get_warm_white()), 1.0f);
  // The channels follow the color temperature at full level on the way, not at the level of the dip
  wait_a_little(state);
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  EXPECT_FLOAT_EQ(std::max(output.cold, output.warm), 1.0f);
  finish(state);
  EXPECT_FLOAT_EQ(std::max(output.cold, output.warm), 1.0f);
  EXPECT_FLOAT_EQ(std::max(state.current_values.get_cold_white(), state.current_values.get_warm_white()), 1.0f);

  const Restored restored = restore_cold_warm_white();
  EXPECT_TRUE(restored.restored);
  EXPECT_FLOAT_EQ(std::max(restored.cold_white, restored.warm_white), 1.0f);
}

// ---- The dip of a color fade ----

namespace {

class RgbwOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::RGB_WHITE});
    return traits;
  }
  void write_state(LightState *state) override {}
};

// The stronger of the red and blue levels shown
float shown_color(LightState &state) {
  float red, green, blue;
  state.current_values.as_rgb(&red, &green, &blue);
  return std::max(red, blue);
}

// Turn the light on red at `brightness`, with `white` on an RGBW light, and fade it to blue, stopped halfway
void halfway_to_blue(LightState &state, float brightness, float white = NAN) {
  auto call = state.make_call();
  call.set_state(true).set_brightness(brightness).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0);
  if (!std::isnan(white))
    call.set_white(white);
  call.perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
  delay(500);
  state.loop();
}

}  // namespace

// Each takeover holds its dip in the brightness, not in a color brightness that the next one dims again
TEST(LightMoveActions, MovesOverRgbwColorFadesDoNotCompoundTheDip) {
  RgbwOutput output;
  LightState state(&output);
  for (int i = 0; i < 5; i++) {
    halfway_to_blue(state, 1.0f, 0.0f);
    ASSERT_TRUE(state.is_transitioning());
    move_brightness(&state, false, 5000, 0.01f, 1.0f);
    wait_a_little(state);
    state.stop_move();
  }
  state.make_call().set_state(true).set_brightness(1.0f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  EXPECT_FLOAT_EQ(state.current_values.get_color_brightness(), 1.0f);
  EXPECT_FLOAT_EQ(shown_color(state), 1.0f);
}

TEST(LightMoveActions, MoveUpOverAnRgbwColorFadeReachesFullColor) {
  RgbwOutput output;
  LightState state(&output);
  halfway_to_blue(state, 0.5f, 0.0f);
  ASSERT_LT(shown_color(state), 0.4f);
  move_brightness(&state, true, 200, 0.01f, 1.0f);
  finish(state);
  EXPECT_FLOAT_EQ(shown_color(state), 1.0f);
}

// Near min_brightness, takeovers of an RGB fade step up to it rather than keep the dip in the color brightness, where
// it would add up; the same with a lit white channel, where the color steps up to full
TEST(LightMoveActions, MovesOverColorFadesNearTheMinimumDoNotCompoundTheDip) {
  struct Case {
    bool rgbw;
    float white;
  };
  for (const Case &c : {Case{false, NAN}, Case{true, 0.3f}}) {
    SCOPED_TRACE(c.rgbw);
    RgbOutput rgb_output;
    RgbwOutput rgbw_output;
    LightState state(c.rgbw ? static_cast<LightOutput *>(&rgbw_output) : &rgb_output);
    for (int i = 0; i < 5; i++) {
      halfway_to_blue(state, 0.22f, c.white);
      ASSERT_TRUE(state.is_transitioning());
      move_brightness(&state, false, 5000, 0.2f, 0.8f);
      wait_a_little(state);
      state.stop_move();
    }
    state.make_call().set_state(true).set_brightness(1.0f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
    state.loop();
    EXPECT_FLOAT_EQ(state.current_values.get_color_brightness(), 1.0f);
    EXPECT_FLOAT_EQ(shown_color(state), 1.0f);
  }
}

// The dip of an RGB fade is not held below min_brightness: a move down steps up to it, at full color
TEST(LightMoveActions, MoveDownOverAnRgbColorFadeNearTheMinimumStepsUpToIt) {
  struct Case {
    float min_brightness, max_brightness, brightness;
  };
  for (const Case &c : {Case{0.2f, 0.8f, 0.22f}, Case{0.1f, 1.0f, 0.15f}}) {
    SCOPED_TRACE(c.brightness);
    RgbOutput output;
    LightState state(&output);
    halfway_to_blue(state, c.brightness);
    ASSERT_LT(shown_color(state), c.min_brightness);
    move_brightness(&state, false, 5000, c.min_brightness, c.max_brightness);
    state.loop();
    EXPECT_FLOAT_EQ(shown_color(state), c.min_brightness);
    state.stop_move();
    state.loop();
    EXPECT_FLOAT_EQ(shown_color(state), c.min_brightness);
    EXPECT_FLOAT_EQ(state.current_values.get_color_brightness(), 1.0f);
  }
}

// ---- Flash ----

// A flash during a move comes back to where the move got, not to where it began or was going
TEST(LightMoveActions, FlashDuringAMoveRestoresWhereTheMoveGot) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  wait_a_little(state);
  const float reached = brightness(state);
  ASSERT_GT(reached, 0.2f);
  state.make_call().set_brightness(1.0f).set_flash_length(40).perform();
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  finish(state);
  EXPECT_FLOAT_EQ(brightness(state), reached);
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), reached);

  // The move ended with the flash: a stop does not jump
  state.stop_move();
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), reached);
}

// A flash ends a move as light.stop does: where it got is saved, though a flash itself saves nothing
TEST(LightMoveActions, FlashDuringAMoveToZeroSavesWhereTheMoveGot) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_save_enabled(true);
  state.setup();
  turn_on_at(state, 0.5f);
  move_brightness(&state, false, 1000, 0.0f, 1.0f);
  wait_a_little(state);
  const float reached = brightness(state);
  ASSERT_LT(reached, 0.5f);
  state.make_call().set_brightness(1.0f).set_flash_length(40).perform();
  finish(state);
  EXPECT_FLOAT_EQ(brightness(state), reached);

  const Restored restored = restore();
  EXPECT_TRUE(restored.restored);
  EXPECT_FLOAT_EQ(restored.brightness, reached);
}

// And a move that is still at 0% leaves the light off, not on and dark
TEST(LightMoveActions, FlashDuringAMoveAtZeroLeavesTheLightOff) {
  BrightnessOutput output;
  LightState state(&output);
  state.loop();
  move_brightness(&state, true, 1000, 0.0f, 1.0f);
  state.make_call().set_state(true).set_brightness(1.0f).set_flash_length(40).perform();
  finish(state);
  EXPECT_FALSE(state.remote_values.is_on());
  EXPECT_FALSE(state.current_values.is_on());
}

// The same for the color a move holds over a color fade
TEST(LightMoveActions, FlashDuringAMoveOverAColorFadeRestoresTheColorShown) {
  RgbOutput output;
  LightState state(&output);
  state.make_call().set_state(true).set_brightness(0.5f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
  wait_a_little(state);

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  wait_a_little(state);
  const LightColorValues reached = state.current_values;
  state.make_call().set_brightness(1.0f).set_rgb(0.0f, 1.0f, 0.0f).set_flash_length(40).perform();
  finish(state);
  EXPECT_EQ(state.current_values, reached);
  EXPECT_EQ(state.remote_values, reached);
}

// The same for a color temperature move
TEST(LightMoveActions, FlashDuringAColorTemperatureMoveRestoresWhereTheMoveGot) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.5f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  move_color_temperature(&state, true, 1000);
  wait_a_little(state);
  const LightColorValues reached = state.current_values;
  ASSERT_GT(reached.get_warm_white(), 0.0f);
  state.make_call().set_brightness(1.0f).set_flash_length(40).perform();
  finish(state);
  EXPECT_EQ(state.current_values, reached);
  EXPECT_EQ(state.remote_values, reached);
}

// A move during a flash takes over from what the flash shows; the flash does not come back
TEST(LightMoveActions, MoveDuringAFlashStartsFromWhatTheFlashShows) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);
  state.make_call().set_brightness(1.0f).set_flash_length(10000).perform();
  state.loop();
  ASSERT_FLOAT_EQ(brightness(state), 1.0f);

  move_brightness(&state, false, 1000, 0.01f, 1.0f);
  EXPECT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  wait_a_little(state);
  const float reached = brightness(state);
  EXPECT_LT(reached, 1.0f);
  EXPECT_GT(reached, 0.8f);

  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), reached);
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), reached);
}

// The flash leads back to 20%: a move up at the flash's 100% holds it there, and a stop keeps it
TEST(LightMoveActions, UpDuringAFlashAtTheLimitHoldsTheFlashBrightness) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);
  state.make_call().set_brightness(1.0f).set_flash_length(10000).perform();
  state.loop();
  ASSERT_FLOAT_EQ(brightness(state), 1.0f);

  move_brightness(&state, true, 1000, 0.01f, 1.0f);
  EXPECT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), 1.0f);
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
}

// The flash leads back to off: DOWN on the light it flashes does nothing, as on the light off
TEST(LightMoveActions, DownDuringAFlashOfALightThatIsOffDoesNothing) {
  BrightnessOutput output;
  LightState state(&output);
  state.loop();
  state.make_call().set_state(true).set_brightness(1.0f).set_flash_length(10000).perform();
  state.loop();
  ASSERT_TRUE(state.current_values.is_on());

  move_brightness(&state, false, 1000, 0.01f, 1.0f);
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  EXPECT_TRUE(state.is_transitioning());
}

// The same for a color temperature move
TEST(LightMoveActions, ColorTemperatureMoveDuringAFlashOfALightThatIsOffDoesNothing) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.loop();
  state.make_call()
      .set_state(true)
      .set_brightness(1.0f)
      .set_color_temperature(153.0f)
      .set_flash_length(10000)
      .perform();
  state.loop();
  ASSERT_TRUE(state.current_values.is_on());

  move_color_temperature(&state, true, 1000);
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  EXPECT_TRUE(state.is_transitioning());
}

// At its limit, the flash leads back to another color temperature: the move holds the one shown, and a stop keeps it
TEST(LightMoveActions, ColorTemperatureMoveAtItsLimitHoldsWhatAFlashShows) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.5f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_color_temperature(500.0f).set_flash_length(10000).perform();
  state.loop();
  ASSERT_FLOAT_EQ(state.current_values.get_color_temperature(), 500.0f);

  move_color_temperature(&state, true, 1000);
  EXPECT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  state.stop_move();
  state.loop();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(state.current_values.get_color_temperature(), 500.0f);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), 500.0f);
}

// A fade of only the brightness has nothing for a color temperature move at its limit to change
TEST(LightMoveActions, ColorTemperatureMoveAtItsLimitLeavesABrightnessFadeAlone) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.2f)
      .set_color_temperature(500.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_brightness(1.0f).set_transition_length(400).perform();
  wait_a_little(state);

  move_color_temperature(&state, true, 1000);
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  finish(state);
  EXPECT_FLOAT_EQ(brightness(state), 1.0f);
}

// With the white channels dark, the dip of a color fade goes into the brightness, so the light does not jump
TEST(LightMoveActions, ColorTemperatureMoveOverAColorFadeWithDarkWhiteKeepsTheColorShown) {
  ColdWarmWhiteOutput output(ColorMode::RGB_COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.6f)
      .set_rgb(1.0f, 0.0f, 0.0f)
      .set_cold_white(0.0f)
      .set_warm_white(0.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
  delay(500);
  state.loop();
  ASSERT_TRUE(state.is_transitioning());
  const float before = shown_color(state);
  ASSERT_LT(before, 0.4f);

  move_color_temperature(&state, true, 2000);
  state.loop();
  EXPECT_NEAR(shown_color(state), before, 0.01f);
  state.stop_move();
  state.loop();
  EXPECT_NEAR(shown_color(state), before, 0.01f);
  EXPECT_FLOAT_EQ(state.current_values.get_color_brightness(), 1.0f);
}

// A flash that sets only some values takes the others from where the move got, not from where it was going
TEST(LightMoveActions, ColorFlashDuringAMoveFlashesAtTheBrightnessShown) {
  RgbOutput output;
  LightState state(&output);
  state.make_call().set_state(true).set_brightness(0.8f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  move_brightness(&state, false, 1000, 0.01f, 1.0f);
  wait_a_little(state);
  const float reached = brightness(state);
  ASSERT_GT(reached, 0.1f);

  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_flash_length(10000).perform();
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), reached);
  EXPECT_FLOAT_EQ(state.current_values.get_blue(), 1.0f);
}

TEST(LightMoveActions, BrightnessFlashDuringAColorTemperatureMoveFlashesAtTheOneShown) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.5f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  move_color_temperature(&state, true, 1000);
  wait_a_little(state);
  const float reached = state.current_values.get_color_temperature();
  ASSERT_LT(reached, 400.0f);

  state.make_call().set_brightness(1.0f).set_flash_length(10000).perform();
  state.loop();
  EXPECT_FLOAT_EQ(brightness(state), 1.0f);
  EXPECT_FLOAT_EQ(state.current_values.get_color_temperature(), reached);
}

}  // namespace esphome::light::testing
