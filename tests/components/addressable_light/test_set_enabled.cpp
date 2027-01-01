#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "esphome/components/addressable_light/addressable_light_display.h"
#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/addressable_light_effect.h"
#include "esphome/components/light/channel_colors.h"
#include "esphome/components/light/light_effect.h"
#include "esphome/components/light/light_state.h"
#include "esphome/core/color.h"
#include "esphome/core/hal.h"

namespace esphome::addressable_light::testing {

namespace {

constexpr uint16_t NUM_LEDS = 2;
constexpr uint32_t EFFECT = 1;
constexpr uint32_t OTHER_EFFECT = 2;
const Color LIGHT_COLOR(255, 0, 0, 0);
const Color DISPLAY_COLOR(0, 255, 0, 0);

class Strip final : public light::BufferedAddressableLight {
 public:
  Strip() : BufferedAddressableLight(light::ChannelColors{0, 1, 2}, NUM_LEDS) {
    this->internal_accessor_.set_buffer(this->buffer_.data(), NUM_LEDS);
    this->accessor_ = &this->internal_accessor_;
  }
  void write_state(light::LightState *state) override {}

 protected:
  std::array<uint8_t, NUM_LEDS * 4> buffer_{};
};

class IdleEffect final : public light::AddressableLightEffect {
 public:
  using AddressableLightEffect::AddressableLightEffect;
  void apply(light::AddressableLight &it, const Color &current_color) override {}
};

}  // namespace

class SetEnabled : public ::testing::Test {
 protected:
  void SetUp() override {
    this->state_.add_effects(this->effects_, 2);
    this->state_.call();  // runs setup() and marks the light as set up
    this->state_.turn_on().set_rgb(1.0f, 0.0f, 0.0f).set_transition_length(0).perform();
    this->display_.set_width(NUM_LEDS);
    this->display_.set_height(1);
    this->display_.set_buffer(this->pixels_.data());
    this->display_.set_light(&this->state_);
    this->pixels_.fill(DISPLAY_COLOR);
  }
  void start_effect_(uint32_t index) { this->state_.make_call().set_effect(index).perform(); }
  uint32_t effect_index_() const { return this->state_.get_current_effect_index(); }
  // The light may draw once, in its next loop
  void expect_display_stays_() {
    delay(2);
    this->state_.loop();
    this->display_.display();
    for (int i = 0; i < 3; i++) {
      EXPECT_EQ(this->strip_[0].get_raw(), DISPLAY_COLOR);
      delay(100);
      this->state_.loop();
    }
    EXPECT_EQ(this->strip_[0].get_raw(), DISPLAY_COLOR);
  }

  Strip strip_;
  light::AddressableLightState state_{&strip_};
  IdleEffect effect_{"effect"};
  IdleEffect other_effect_{"other"};
  light::LightEffect *effects_[2]{&this->effect_, &this->other_effect_};
  std::array<Color, NUM_LEDS> pixels_{};
  AddressableLightDisplay display_;
};

// https://github.com/esphome/esphome/issues/25190
TEST_F(SetEnabled, StopsEffectStartedWhileEnabled) {
  this->start_effect_(EFFECT);
  this->display_.set_enabled(true);
  EXPECT_EQ(this->effect_index_(), 0u);
  this->display_.set_enabled(false);
  EXPECT_EQ(this->effect_index_(), EFFECT);
}

// Taking over from the light starts its default transition
TEST_F(SetEnabled, LightDoesNotFadeOverTheDisplay) {
  this->state_.set_default_transition_length(1000);
  this->start_effect_(EFFECT);
  this->display_.set_enabled(true);
  this->expect_display_stays_();
}

TEST_F(SetEnabled, EndsAFadeThatIsAlreadyRunning) {
  this->state_.set_default_transition_length(1000);
  this->display_.set_enabled(false);
  ASSERT_TRUE(this->state_.is_transitioning());
  this->display_.set_enabled(true);
  this->expect_display_stays_();
}

TEST_F(SetEnabled, VisibleWithTheLightTurnedOffBefore) {
  this->state_.set_default_transition_length(1000);
  this->display_.set_enabled(false);
  this->state_.turn_off().perform();
  this->display_.set_enabled(true);
  this->expect_display_stays_();
}

TEST_F(SetEnabled, VisibleWithTheLightOffAndNoFade) {
  this->state_.set_default_transition_length(1000);
  this->display_.set_enabled(false);
  this->state_.turn_off().set_transition_length(0).perform();
  this->display_.set_enabled(true);
  this->expect_display_stays_();
}

// Without a transition the display keeps the light's brightness
TEST_F(SetEnabled, NoTransitionKeepsTheLightsBrightness) {
  this->display_.set_enabled(false);
  this->state_.turn_on().set_brightness(0.5f).perform();
  this->display_.set_enabled(true);
  this->display_.display();
  EXPECT_LT(this->strip_[0].get_raw().g, DISPLAY_COLOR.g);
  EXPECT_GT(this->strip_[0].get_raw().g, 0);
}

// As from an on_boot automation with a high priority
TEST(SetEnabledBeforeSetup, DoesNotTouchTheLight) {
  Strip strip;
  light::AddressableLightState state(&strip);
  AddressableLightDisplay display;
  display.set_light(&state);
  display.set_enabled(false);
  EXPECT_FALSE(display.get_enabled());
}

TEST_F(SetEnabled, FirstDisableWipesTheDisplay) {
  this->display_.display();
  ASSERT_EQ(this->strip_[0].get_raw(), DISPLAY_COLOR);
  this->display_.set_enabled(false);
  EXPECT_EQ(this->strip_[0].get_raw(), LIGHT_COLOR);
}

TEST_F(SetEnabled, FirstDisableKeepsARunningEffect) {
  this->start_effect_(EFFECT);
  this->display_.set_enabled(false);
  EXPECT_EQ(this->effect_index_(), EFFECT);
}

TEST_F(SetEnabled, EnableAgainKeepsTheSavedEffect) {
  this->display_.set_enabled(false);
  this->start_effect_(OTHER_EFFECT);
  this->display_.set_enabled(true);
  EXPECT_EQ(this->effect_index_(), 0u);
  this->display_.set_enabled(true);
  this->display_.set_enabled(false);
  EXPECT_EQ(this->effect_index_(), OTHER_EFFECT);
}

TEST_F(SetEnabled, EffectStartedMeanwhileReplacesTheSavedEffect) {
  this->display_.set_enabled(false);
  this->start_effect_(EFFECT);
  this->display_.set_enabled(true);
  this->start_effect_(OTHER_EFFECT);
  this->display_.set_enabled(false);
  EXPECT_EQ(this->effect_index_(), OTHER_EFFECT);
}

}  // namespace esphome::addressable_light::testing
