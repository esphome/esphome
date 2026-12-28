#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/automation.h"
#include "esphome/components/light/base_light_effects.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/components/light/transformers.h"
#include "esphome/core/hal.h"
#include "gamma_table_fixture.h"

#include "light_move_test_helpers.h"

// LightState::perform_move() and stop_move()

namespace esphome::light::testing {

namespace {

// Makes a call of its own while a call is validated, as a log callback of a VERBOSE perform() would: before the call
// starts its transition
class CallingOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::BRIGHTNESS});
    if (this->state != nullptr && !this->calling) {
      this->calling = true;
      this->state->make_call().set_brightness(0.3f).set_transition_length(10000).perform();
      this->calling = false;
    }
    return traits;
  }
  void write_state(LightState *state) override {}
  LightState *state{nullptr};
  bool calling{false};
};

// An RGB strip without a buffer: only the values the light state keeps matter here
class NullStrip : public AddressableLight {
 public:
  int32_t size() const override { return 1; }
  void clear_effect_data() override {}
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::RGB});
    return traits;
  }
  void write_state(LightState *state) override {}
};

// A one-pixel RGB strip with a buffer, as the LED outputs have: what a transition draws can be read back
class BufferedStrip : public AddressableLight {
 public:
  BufferedStrip()
      : internal_accessor_(this->buffer_, this->buffer_ + 4, light::ChannelColors{0, 1, 2, 3}, &this->correction_) {
    this->accessor_ = &this->internal_accessor_;
  }
  int32_t size() const override { return 1; }
  void clear_effect_data() override {}
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({this->mode});
    return traits;
  }
  void write_state(LightState *state) override {}
  ColorMode mode{ColorMode::RGB};
  float drawn() { return (*this)[0].get().red / 255.0f; }
  Color drawn_color() { return (*this)[0].get(); }

 protected:
  uint8_t buffer_[5]{};
  light::CorrectedBufferColorAccessor internal_accessor_;
};

// Starts a transition to on at 0% from the first publish it sees
class TransitionOnPublish : public LightRemoteValuesListener {
 public:
  explicit TransitionOnPublish(LightState *state) : state_(state) {}
  void on_light_remote_values_update() override {
    if (this->armed_) {
      this->armed_ = false;
      this->state_->make_call().set_state(true).set_brightness(0.0f).set_transition_length(20).perform();
    }
  }

 protected:
  LightState *state_;
  bool armed_{true};
};

// Counts the notifications, and on the first one issues a command of its own
class ReachedListener : public LightTargetStateReachedListener {
 public:
  explicit ReachedListener(LightState *state = nullptr) : state_(state) {}
  void on_light_target_state_reached() override {
    if (this->reached++ == 0 && this->state_ != nullptr)
      this->state_->make_call().set_state(true).set_brightness(0.7f).set_transition_length(0).perform();
  }
  int reached{0};

 protected:
  LightState *state_;
};

// Lets a test move a transition forward without waiting
class TestTransition : public LightTransitionTransformer {
 public:
  using LightTransitionTransformer::LightTransitionTransformer;
  void advance(uint32_t ms) { this->start_time_ -= ms; }
};

LightColorValues on_at(float brightness) {
  LightColorValues values;
  values.set_color_mode(ColorMode::BRIGHTNESS);
  values.set_state(true);
  values.set_brightness(brightness);
  return values;
}

float brightness_after_quarter(bool linear) {
  TestTransition transition(linear);
  transition.setup(on_at(0.2f), on_at(0.6f), 1000);
  transition.advance(250);
  auto values = transition.apply();
  return values.has_value() ? values->get_brightness() : NAN;
}

void move_to(LightState &state, float target, uint32_t length) {
  auto call = state.make_call();
  call.set_state(true).set_brightness(target).set_transition_length(length);
  state.perform_move(call, state.get_shown_values(), LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS);
}

}  // namespace

TEST(LightMove, LinearTransitionRunsAtConstantSpeed) {
  EXPECT_NEAR(brightness_after_quarter(true), 0.3f, 0.01f);
  // The default eases in: a quarter of the way in time is about a tenth of the way in value
  EXPECT_NEAR(brightness_after_quarter(false), 0.2f + 0.4f * 0.1035f, 0.01f);
}

TEST(LightMove, StopFreezesAMove) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);

  move_to(state, 1.0f, 1000);
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  wait_a_little(state);
  const float reached = state.current_values.get_brightness();
  EXPECT_GT(reached, 0.2f);
  EXPECT_LT(reached, 1.0f);

  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_EQ(state.remote_values, state.current_values);
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), reached);
  wait_a_little(state);
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), reached);
}

// Only a move is frozen: a regular transition (a turn off too), a flash and an effect run on
TEST(LightMove, StopLeavesATransitionRunning) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.8f);

  state.make_call().set_brightness(1.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  state.clear_called();
  state.stop_move();
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);

  state.make_call().set_state(false).set_transition_length(1000).perform();
  wait_a_little(state);
  state.clear_called();
  state.stop_move();
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_FALSE(state.remote_values.is_on());
}

TEST(LightMove, StopWithNothingChangingDoesNothing) {
  BrightnessOutput output;
  LightState state(&output);
  PublishListener listener;
  state.add_remote_values_listener(&listener);
  turn_on_at(state, 0.5f);
  state.clear_called();
  const int published = listener.published;

  state.stop_move();
  EXPECT_FALSE(state.called_since_clear());
  EXPECT_EQ(listener.published, published);
}

TEST(LightMove, StopLeavesAFlashRunning) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);
  state.make_call().set_brightness(1.0f).set_flash_length(10000).perform();
  state.clear_called();

  state.stop_move();
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FALSE(state.called_since_clear());
}

TEST(LightMove, StopLeavesAPulseEffectRunning) {
  BrightnessOutput output;
  LightState state(&output);
  PulseLightEffect pulse("Pulse");
  pulse.set_transition_on_length(1000);
  pulse.set_transition_off_length(1000);
  pulse.set_update_interval(2000);
  LightEffect *effects[] = {&pulse};
  state.add_effects(effects, 1);
  state.setup();
  state.loop();
  state.make_call().set_state(true).set_effect("Pulse").perform();
  state.loop();
  wait_a_little(state);
  ASSERT_TRUE(state.is_transitioning());
  state.clear_called();

  state.stop_move();
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_EQ(state.get_current_effect_index(), 1u);
  EXPECT_FALSE(state.called_since_clear());
}

TEST(LightMove, StopLeavesAnAddressableTransitionRunning) {
  NullStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.2f);

  // The strip's own transition writes the LEDs and leaves current_values where it started
  state.make_call().set_brightness(1.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  wait_a_little(state);
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), 0.2f);
  const float shown = state.get_shown_values().get_brightness();
  EXPECT_GT(shown, 0.2f);
  EXPECT_LT(shown, 1.0f);
  state.clear_called();

  state.stop_move();
  EXPECT_TRUE(state.is_transitioning());
  EXPECT_FALSE(state.called_since_clear());
}

// Where the strip's own transition is shown is where its last frame got to, not where the clock says
TEST(LightMove, ShownValuesOfAnAddressableTransitionAreOfTheLastFrame) {
  NullStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.2f);

  state.make_call().set_brightness(1.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  wait_a_little(state);
  const float shown = state.get_shown_values().get_brightness();
  ASSERT_GT(shown, 0.2f);
  delay(120);  // no loop(): the strip is not updated
  EXPECT_FLOAT_EQ(state.get_shown_values().get_brightness(), shown);
  wait_a_little(state);
  EXPECT_GT(state.get_shown_values().get_brightness(), shown);
}

// The turn-off at the end of a move to 0% is still the move's doing
TEST(LightMove, AMoveToOffKeepsItsCallerIdToTheEnd) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.2f);
  std::vector<LightCallerId> published;
  state.add_remote_values_callback([&]() { published.push_back(state.get_caller_id()); });

  auto call = state.make_call();
  call.set_state(true).set_brightness(0.0f).set_transition_length(20);
  call.set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  state.perform_move(call, state.get_shown_values(), LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS);
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  finish(state);

  EXPECT_FALSE(state.remote_values.is_on());
  // The start of the move and the turn-off
  EXPECT_EQ(published,
            (std::vector<LightCallerId>{LightCallerId::LIGHT_CALLER_ID_ZIGBEE, LightCallerId::LIGHT_CALLER_ID_ZIGBEE}));
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_NONE);
}

// The light keeps a finished transition for the next one; what it reached is not shown any more
TEST(LightMove, ShownValuesIgnoreAFinishedAddressableTransition) {
  NullStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.2f);

  state.make_call().set_brightness(1.0f).set_transition_length(20).perform();
  finish(state);
  turn_on_at(state, 0.4f);
  EXPECT_FLOAT_EQ(state.get_shown_values().get_brightness(), 0.4f);
}

TEST(LightMove, MoveFromAnAddressableTurnOnStartsWhereItGot) {
  NullStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  state.loop();

  state.make_call().set_state(true).set_brightness(1.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  wait_a_little(state);
  const LightColorValues shown = state.get_shown_values();
  EXPECT_TRUE(shown.is_on());
  EXPECT_GT(shown.get_brightness(), 0.0f);

  auto call = state.make_call();
  call.set_state(true).set_brightness(0.0f).set_transition_length(10000);
  state.perform_move(call, shown, LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS);
  EXPECT_EQ(state.current_values, shown);
  wait_a_little(state);
  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_LE(state.current_values.get_brightness(), shown.get_brightness());
  EXPECT_GT(state.current_values.get_brightness(), 0.0f);
}

// While an effect drives the strip, the transition fades current_values; that stays where it is shown once the effect
// stops, as a turn-off does before it starts its fade
TEST(LightMove, ShownValuesOfAnAddressableTransitionUnderAnEffectThatStopped) {
  NullStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.2f);
  strip.set_effect_active(true);

  state.make_call().set_brightness(1.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  wait_a_little(state);
  const float shown = state.current_values.get_brightness();
  ASSERT_GT(shown, 0.2f);
  strip.set_effect_active(false);
  EXPECT_FLOAT_EQ(state.get_shown_values().get_brightness(), shown);
}

// Before the strip has drawn a frame of its turn-on, the light is still off, not on at 0%
TEST(LightMove, ShownValuesOfAnAddressableTurnOnBeforeTheFirstFrameAreOff) {
  NullStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  state.loop();

  state.make_call().set_state(true).set_brightness(1.0f).set_transition_length(1000).perform();
  EXPECT_FALSE(state.get_shown_values().is_on());
  wait_a_little(state);
  wait_a_little(state);
  EXPECT_TRUE(state.get_shown_values().is_on());
}

// A transition that replaces the strip's own one starts from its last frame, not from where that one began
TEST(LightMove, ShownValuesOfAnAddressableTransitionThatReplacesAnotherStartWhereItGot) {
  NullStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.2f);

  state.make_call().set_brightness(1.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  wait_a_little(state);
  const float shown = state.get_shown_values().get_brightness();
  ASSERT_GT(shown, 0.2f);

  state.make_call().set_brightness(0.9f).set_transition_length(1000).perform();
  EXPECT_FLOAT_EQ(state.get_shown_values().get_brightness(), shown);
}

// On a strip with a buffer, the values shown go on from the last frame of the transition replaced, and follow the LEDs
TEST(LightMove, ShownValuesOfAReplacingAddressableTransitionFollowTheLeds) {
  BufferedStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.2f);

  state.make_call().set_brightness(1.0f).set_transition_length(1000).perform();
  for (int i = 0; i < 10; i++)
    wait_a_little(state);
  const float replaced_at = strip.drawn();
  ASSERT_GT(replaced_at, 0.25f);
  EXPECT_NEAR(state.get_shown_values().get_brightness(), replaced_at, 0.02f);

  state.make_call().set_brightness(0.3f).set_transition_length(1000).perform();
  EXPECT_NEAR(state.get_shown_values().get_brightness(), replaced_at, 0.02f);
  for (int i = 0; i < 4; i++) {
    wait_a_little(state);
    const float shown = state.get_shown_values().get_brightness();
    EXPECT_NEAR(shown, strip.drawn(), 0.02f);
    EXPECT_LE(shown, replaced_at + 0.02f);
    EXPECT_GE(shown, 0.3f - 0.02f);
  }
}

TEST(LightMove, ColorTemperatureMoveKeepsColdWarmWhiteBright) {
  for (ColorMode mode : {ColorMode::COLD_WARM_WHITE, ColorMode::RGB_COLD_WARM_WHITE}) {
    SCOPED_TRACE(static_cast<int>(mode));
    ColdWarmWhiteOutput output(mode);
    LightState state(&output);
    state.make_call().set_state(true).set_color_temperature(153.0f).set_transition_length(0).perform();
    state.loop();

    auto call = state.make_call();
    call.set_color_temperature(500.0f).set_transition_length(1000);
    state.perform_move(call, state.get_shown_values(), LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE);
    wait_a_little(state);
    const float mireds = state.current_values.get_color_temperature();
    EXPECT_GT(mireds, 153.0f);
    EXPECT_LT(mireds, 500.0f);

    // The channels of a call to the same color temperature
    ColdWarmWhiteOutput reference_output(mode);
    LightState reference(&reference_output);
    reference.make_call().set_state(true).set_color_temperature(mireds).set_transition_length(0).perform();
    reference.loop();
    EXPECT_FLOAT_EQ(output.cold, reference_output.cold);
    EXPECT_FLOAT_EQ(output.warm, reference_output.warm);

    state.stop_move();
    state.loop();
    EXPECT_FLOAT_EQ(output.cold, reference_output.cold);
    EXPECT_FLOAT_EQ(output.warm, reference_output.warm);
    EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), mireds);
  }
}

TEST(LightMove, StopKeepsChannelsSetDirectly) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.4f)
      .set_cold_white(1.0f)
      .set_warm_white(0.3f)
      .set_transition_length(0)
      .perform();
  state.loop();

  move_to(state, 1.0f, 1000);
  wait_a_little(state);
  state.stop_move();
  EXPECT_FLOAT_EQ(state.remote_values.get_cold_white(), 1.0f);
  EXPECT_FLOAT_EQ(state.remote_values.get_warm_white(), 0.3f);
}

// The LEDs fade brightness times color, so the values shown must multiply to what is drawn when both change
TEST(LightMove, ShownValuesOfAnAddressableColorTransitionFollowTheLeds) {
  struct Case {
    float brightness, color_brightness, red, blue;
  };
  const Case cases[][2] = {
      {{0.2f, 1.0f, 1.0f, 0.0f}, {1.0f, 0.2f, 1.0f, 0.0f}},  // opposing levels, the same red throughout
      {{0.3f, 1.0f, 1.0f, 0.0f}, {0.9f, 1.0f, 0.0f, 1.0f}},  // red to blue
  };
  for (const auto &[from, to] : cases) {
    BufferedStrip strip;
    LightState state(&strip);
    strip.setup_state(&state);
    auto call = [&state](const Case &c, uint32_t length) {
      state.make_call()
          .set_state(true)
          .set_brightness(c.brightness)
          .set_color_brightness(c.color_brightness)
          .set_rgb(c.red, 0.0f, c.blue)
          .set_transition_length(length)
          .perform();
      state.loop();
    };
    call(from, 0);
    call(to, 1000);
    for (int i = 0; i < 12; i++)
      wait_a_little(state);
    ASSERT_TRUE(state.is_transitioning());

    const Color drawn = strip.drawn_color();
    const LightColorValues shown = state.get_shown_values();
    float red, green, blue;
    shown.as_rgb(&red, &green, &blue);
    EXPECT_NEAR(red, drawn.red / 255.0f, 0.02f);
    EXPECT_NEAR(blue, drawn.blue / 255.0f, 0.02f);

    // Taking over does not jump
    move_to(state, shown.get_brightness(), 10000);
    state.loop();
    state.loop();
    EXPECT_NEAR(strip.drawn_color().red * state.current_values.get_brightness(), drawn.red, 6.0f);
  }
}

// Halfway between two colors both are dim; the move must not keep that dip as the color brightness
TEST(LightMove, MoveDuringAnAddressableColorTransitionKeepsTheColorBrightness) {
  for (float color_brightness : {1.0f, 0.5f}) {
    for (float from_brightness : {0.3f, 0.9f}) {
      SCOPED_TRACE(::testing::Message() << color_brightness << " from " << from_brightness);
      BufferedStrip strip;
      LightState state(&strip);
      strip.setup_state(&state);
      state.make_call()
          .set_state(true)
          .set_brightness(from_brightness)
          .set_color_brightness(color_brightness)
          .set_rgb(1.0f, 0.0f, 0.0f)
          .set_transition_length(0)
          .perform();
      state.loop();
      state.make_call().set_brightness(0.9f).set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
      for (int i = 0; i < 12; i++)
        wait_a_little(state);
      ASSERT_TRUE(state.is_transitioning());
      ASSERT_GT(strip.drawn_color().red, 10);
      ASSERT_GT(strip.drawn_color().blue, 10);

      move_brightness(&state, true, 100, 0.01f, 1.0f);
      EXPECT_NEAR(state.remote_values.get_color_brightness(), color_brightness, 0.001f);
      finish(state);
      // The color shown when the move took over, at full
      const Color end = strip.drawn_color();
      EXPECT_GT(end.red, 10);
      EXPECT_GT(end.blue, 10);
      EXPECT_NEAR(std::max(end.red, end.blue), color_brightness * 255.0f, 3.0f);
    }
  }
}

// light.stop keeps the color the strip showed when the move took over, not the transition's target
TEST(LightMove, StopOfAMoveOverAnAddressableColorTransitionKeepsTheColorShown) {
  BufferedStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  state.make_call().set_state(true).set_brightness(0.6f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
  for (int i = 0; i < 12; i++)
    wait_a_little(state);
  ASSERT_TRUE(state.is_transitioning());
  const Color drawn = strip.drawn_color();
  ASSERT_GT(drawn.red, 10);
  ASSERT_GT(drawn.blue, 10);
  float red, green, blue;
  state.get_shown_values().as_rgb(&red, &green, &blue);

  move_brightness(&state, true, 100000, 0.01f, 1.0f);
  state.loop();
  wait_a_little(state);
  state.stop_move();
  state.loop();
  EXPECT_FALSE(state.is_transitioning());
  float held_red, held_green, held_blue;
  state.current_values.as_rgb(&held_red, &held_green, &held_blue);
  EXPECT_NEAR(held_red, red, 0.01f);
  EXPECT_NEAR(held_blue, blue, 0.01f);
  const Color held = strip.drawn_color();
  EXPECT_NEAR(static_cast<float>(held.red) / held.blue, static_cast<float>(drawn.red) / drawn.blue, 0.05f);
}

// A partition that starts with a monochromatic light reports BRIGHTNESS, but draws color on its RGB LEDs
TEST(LightMove, MoveDuringAnAddressableBrightnessModeTransitionKeepsTheLedsLit) {
  BufferedStrip strip;
  strip.mode = ColorMode::BRIGHTNESS;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.4f);
  state.make_call().set_brightness(0.9f).set_transition_length(1000).perform();
  for (int i = 0; i < 12; i++)
    wait_a_little(state);
  ASSERT_TRUE(state.is_transitioning());
  const float drawn = strip.drawn();
  ASSERT_GT(drawn, 0.4f);

  move_to(state, 1.0f, 10000);
  state.loop();
  state.loop();
  EXPECT_NEAR(strip.drawn() * state.current_values.get_brightness(), drawn, 0.03f);
}

// Each takeover must not lower the color brightness further, or a later turn-on stays dim at 100%
TEST(LightMove, RepeatedMovesOverAnAddressableColorTransitionKeepFullColorBrightness) {
  BufferedStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  state.make_call().set_state(true).set_brightness(1.0f).set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
  state.loop();
  for (int i = 0; i < 5; i++) {
    SCOPED_TRACE(i);
    const float red = i % 2;
    state.make_call().set_brightness(0.5f).set_rgb(red, 0.0f, 1.0f - red).set_transition_length(1000).perform();
    for (int j = 0; j < 12; j++)
      wait_a_little(state);
    ASSERT_TRUE(state.is_transitioning());
    move_brightness(&state, true, 100, 0.01f, 1.0f);
    finish(state);
  }

  state.make_call().set_state(true).set_transition_length(0).perform();
  state.loop();
  EXPECT_NEAR(state.remote_values.get_color_brightness(), 1.0f, 0.001f);
  EXPECT_NEAR(std::max(strip.drawn_color().red, strip.drawn_color().blue), 255.0f, 3.0f);
}

TEST(LightMove, MoveToZeroTurnsTheLightOffAtTheEnd) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.5f);

  move_to(state, 0.0f, 20);
  EXPECT_TRUE(state.remote_values.is_on());
  finish(state);
  EXPECT_FALSE(state.current_values.is_on());
  EXPECT_FALSE(state.remote_values.is_on());
}

TEST(LightMove, MoveToZeroNotifiesTargetStateReachedOnce) {
  BrightnessOutput output;
  LightState state(&output);
  ReachedListener listener;
  state.add_target_state_reached_listener(&listener);
  turn_on_at(state, 0.5f);
  listener.reached = 0;

  move_to(state, 0.0f, 20);
  finish(state);
  EXPECT_FALSE(state.remote_values.is_on());
  EXPECT_EQ(listener.reached, 1);
}

TEST(LightMove, CommandFromAListenerAtTheEndOfAMoveToZeroIsKept) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.5f);
  ReachedListener listener(&state);
  state.add_target_state_reached_listener(&listener);

  move_to(state, 0.0f, 20);
  finish(state);
  state.loop();
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 0.7f);
  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), 0.7f);
}

TEST(LightMove, ColorTemperatureMoveOfALightOnAtZeroLeavesItOn) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.0f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  ASSERT_TRUE(state.current_values.is_on());
  ASSERT_FLOAT_EQ(state.current_values.get_brightness(), 0.0f);

  auto call = state.make_call();
  call.set_color_temperature(500.0f).set_transition_length(20);
  state.perform_move(call, state.get_shown_values(), LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE);
  finish(state);
  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(state.current_values.get_color_temperature(), 500.0f);
}

TEST(LightMove, CallAfterAMoveWithoutTransitionIsNotAMove) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.5f);

  auto instant = state.make_call();
  instant.set_brightness(0.4f).set_transition_length(0);
  state.perform_move(instant, state.get_shown_values(), LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS);
  // A move would turn the light off at the end
  state.make_call().set_state(true).set_brightness(0.0f).set_transition_length(20).perform();
  finish(state);
  EXPECT_TRUE(state.current_values.is_on());
}

TEST(LightMove, CallFromAListenerDuringAMoveIsNotAMove) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 0.5f);
  TransitionOnPublish listener(&state);
  state.add_remote_values_listener(&listener);

  move_to(state, 1.0f, 10000);
  finish(state);
  EXPECT_TRUE(state.current_values.is_on());
}

// The move is carried by its call: a call made while it performs does not take it, and the move runs and stops
TEST(LightMove, CallMadeWhileTheMoveCallPerformsDoesNotTakeTheMove) {
  CallingOutput output;
  LightState state(&output);
  turn_on_at(state, 0.5f);

  output.state = &state;
  move_to(state, 1.0f, 10000);
  output.state = nullptr;
  ASSERT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  wait_a_little(state);
  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_GT(state.current_values.get_brightness(), 0.5f);
  EXPECT_LT(state.current_values.get_brightness(), 1.0f);
}

// The stop freezes the brightness only. Replaying the RGB of a transition's middle through a call would normalise
// it to full brightness: (0.5, 0, 0.5) to (1, 0, 1).
TEST(LightMove, StopOfABrightnessMoveDoesNotReplayTheRgbOfATransition) {
  RgbOutput output;
  LightState state(&output);
  state.make_call().set_state(true).set_rgb(1.0f, 0.0f, 0.0f).set_brightness(0.5f).set_transition_length(0).perform();
  state.loop();
  state.make_call().set_rgb(0.0f, 0.0f, 1.0f).set_transition_length(1000).perform();
  wait_a_little(state);
  ASSERT_GT(output.red, 0.0f);
  ASSERT_GT(output.blue, 0.0f);

  move_to(state, 0.8f, 1000);
  wait_a_little(state);
  state.stop_move();
  state.loop();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FLOAT_EQ(output.red, 0.0f);
  EXPECT_FLOAT_EQ(output.blue, state.current_values.get_brightness());
  EXPECT_GT(state.current_values.get_brightness(), 0.5f);
  EXPECT_LT(state.current_values.get_brightness(), 0.8f);
}

// A color temperature move that starts during a move of brightness to 0% does not turn the light off at its end
TEST(LightMove, ColorTemperatureMoveEndsOnEvenIfBrightnessMoveWasHeadedForZero) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.6f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  move_to(state, 0.0f, 1000);
  wait_a_little(state);
  const float shown = state.current_values.get_brightness();
  ASSERT_GT(shown, 0.0f);

  // What light.move on color temperature does: hold the brightness, change the color temperature
  auto call = state.make_call();
  call.set_state(true).set_brightness(shown).set_color_temperature(500.0f).set_transition_length(20);
  state.perform_move(call, state.get_shown_values(), LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE);
  finish(state);
  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), shown);
}

// A move to 0% whose end is applied by the next loop(), after its time is up, is stopped where it was last applied
TEST(LightMove, StopAfterTheMoveTimeIsUpFreezesTheLastAppliedValue) {
  BrightnessOutput output;
  LightState state(&output);
  turn_on_at(state, 1.0f);
  move_to(state, 0.0f, 1);
  delay(3);
  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_TRUE(state.remote_values.is_on());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  state.loop();
  EXPECT_FLOAT_EQ(state.current_values.get_brightness(), 1.0f);
}

TEST(LightMove, IsMovingTellsTheAttribute) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.make_call()
      .set_state(true)
      .set_brightness(0.6f)
      .set_color_temperature(153.0f)
      .set_transition_length(0)
      .perform();
  state.loop();
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  move_to(state, 1.0f, 1000);
  EXPECT_TRUE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_COLOR_TEMPERATURE));
  state.stop_move();
  EXPECT_FALSE(state.is_moving(LightMoveKind::LIGHT_MOVE_KIND_BRIGHTNESS));
}

// The color temperature of channels is derived from them when the stored one is not a number: no conversion of it
TEST(LightMove, ShownColorTemperatureOfNotANumberComesFromTheChannels) {
  ColdWarmWhiteOutput output(ColorMode::COLD_WARM_WHITE);
  LightState state(&output);
  state.set_gamma_table(&production_gamma_table());
  LightColorValues values;
  values.set_color_mode(ColorMode::COLD_WARM_WHITE);
  values.set_state(true);
  values.set_brightness(1.0f);
  values.set_color_temperature(NAN);
  values.set_cold_white(1.0f);
  values.set_warm_white(0.5f);
  const float warm = state.gamma_correct_lut(0.5f);
  const float expected = 153.0f + warm / (1.0f + warm) * 347.0f;
  EXPECT_NEAR(state.get_shown_color_temperature(values, 153.0f, 500.0f), expected, 0.01f);
}

// A move frozen at 0% turns the light off, as the end of a move to 0% does, not leave it on at 0%
TEST(LightMove, StopAtZeroBrightnessTurnsTheLightOff) {
  BrightnessOutput output;
  LightState state(&output);
  state.make_call().set_state(true).set_brightness(0.0f).set_transition_length(0).perform();
  state.loop();
  ASSERT_TRUE(state.current_values.is_on());
  move_to(state, 1.0f, 1);
  delay(3);
  state.stop_move();
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FALSE(state.remote_values.is_on());
  state.loop();
  EXPECT_FALSE(state.current_values.is_on());
}

// A move during a strip's flash takes over from what the LEDs show, not from the values before the flash
TEST(LightMove, MoveDuringAnAddressableFlashStartsFromWhatTheFlashShows) {
  BufferedStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  turn_on_at(state, 0.2f);
  state.make_call().set_brightness(1.0f).set_flash_length(10000).perform();
  wait_a_little(state);
  ASSERT_GT(strip.drawn(), 0.9f);

  move_to(state, 0.0f, 10000);
  EXPECT_GT(state.current_values.get_brightness(), 0.9f);
  wait_a_little(state);
  state.loop();
  EXPECT_GT(state.current_values.get_brightness(), 0.9f);
}

// During a strip flash's fade back, the shown values start from the flash, not from the values before it
TEST(LightMove, ShownValuesOfAnAddressableFlashFadingBackStartFromTheFlash) {
  BufferedStrip strip;
  LightState state(&strip);
  strip.setup_state(&state);
  state.set_flash_transition_length(400);
  turn_on_at(state, 0.2f);
  state.make_call().set_brightness(1.0f).set_flash_length(1000).perform();
  const uint32_t start = millis();
  while (millis() - start < 680) {
    delay(20);
    state.loop();
  }
  ASSERT_TRUE(state.is_transitioning());
  ASSERT_GT(strip.drawn(), 0.5f);
  EXPECT_GT(state.get_shown_values().get_brightness(), 0.5f);
}

}  // namespace esphome::light::testing
