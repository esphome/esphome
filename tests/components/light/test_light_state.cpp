#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/components/light/transformers.h"
#include "esphome/core/hal.h"

namespace esphome::light::testing {

namespace {

class BrightnessOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::BRIGHTNESS});
    return traits;
  }
  void write_state(LightState *state) override {}
};

class CountingTransitionOutput : public BrightnessOutput {
 public:
  std::unique_ptr<LightTransformer> create_default_transition() override {
    this->transition_creations++;
    return make_unique<LightTransitionTransformer>();
  }
  uint32_t transition_creations{0};
};

class InspectableTransition : public LightTransitionTransformer {
 public:
  bool changing_color_mode() const { return this->changing_color_mode_; }
};

}  // namespace

// get_gamma_correct() reads the gamma codegen stores after the lookup table, rounded to two decimals.
TEST(LightStateGamma, ReadsTheGammaStoredWithTheTable) {
  static constexpr GammaTable TABLE{{}, 280};
  BrightnessOutput output;
  LightState state(&output);
  state.set_gamma_table(&TABLE);
  EXPECT_FLOAT_EQ(state.get_gamma_correct(), 2.8f);
  EXPECT_EQ(state.get_gamma_table(), TABLE.lut);
}

TEST(LightStateGamma, IsZeroWithoutATable) {
  BrightnessOutput output;
  LightState state(&output);
  EXPECT_FLOAT_EQ(state.get_gamma_correct(), 0.0f);
  EXPECT_EQ(state.get_gamma_table(), nullptr);
}

TEST(LightCall, CallerIdIsScopedToTheCallAndActiveTransition) {
  BrightnessOutput output;
  LightState state(&output);
  state.setup();
  state.loop();
  std::vector<uint8_t> published_caller_ids;
  uint8_t target_reached_caller_id = 0;
  state.add_remote_values_callback([&]() { published_caller_ids.push_back(state.get_caller_id()); });
  state.add_target_state_reached_callback([&]() { target_reached_caller_id = state.get_caller_id(); });

  state.make_call().set_state(true).set_transition_length(0).set_caller_id(0x34).perform();
  ASSERT_EQ(published_caller_ids.back(), 0x34);
  EXPECT_EQ(state.get_caller_id(), 0);

  published_caller_ids.clear();
  state.turn_on().set_brightness(0.5f).set_transition_length(100).set_caller_id(0x56).perform();
  ASSERT_TRUE(state.is_transitioning());
  state.publish_state();
  EXPECT_EQ(published_caller_ids.back(), 0x56);
  EXPECT_EQ(state.get_caller_id(), 0x56);

  for (int i = 0; i < 30 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_EQ(target_reached_caller_id, 0x56);
  EXPECT_EQ(state.get_caller_id(), 0);
}

TEST(LightState, FlashRestoreAndExternalStateDoNotRetainCallerId) {
  BrightnessOutput output;
  LightState state(&output);
  state.setup();
  state.loop();
  std::vector<uint8_t> published_caller_ids;
  state.add_remote_values_callback([&]() { published_caller_ids.push_back(state.get_caller_id()); });

  state.make_call().set_state(true).set_transition_length(0).set_caller_id(ZIGBEE_CALLER_ID).perform();
  state.loop();
  EXPECT_EQ(state.get_caller_id(), 0);

  LightColorValues imported = state.remote_values;
  imported.set_brightness(0.7f);
  ASSERT_TRUE(state.set_external_state(imported));
  EXPECT_EQ(published_caller_ids.back(), 0);

  state.loop();
  published_caller_ids.clear();
  state.make_call().set_brightness(0.4f).set_flash_length(50).perform();
  for (int i = 0; i < 40 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }

  ASSERT_FALSE(state.is_transitioning());
  ASSERT_GE(published_caller_ids.size(), 2u);
  EXPECT_EQ(published_caller_ids.back(), 0);
  EXPECT_EQ(state.get_caller_id(), 0);
}

TEST(LightStateTransitions, ReusesDefaultTransformerAcrossRetargetsAndTransitions) {
  CountingTransitionOutput output;
  LightState state(&output);
  state.setup();
  state.loop();

  state.turn_on().set_brightness(0.5f).set_transition_length(100).perform();
  ASSERT_EQ(output.transition_creations, 1u);
  state.turn_on().set_brightness(0.75f).set_transition_length(100).perform();
  EXPECT_EQ(output.transition_creations, 1u);

  for (int i = 0; i < 30 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }
  ASSERT_FALSE(state.is_transitioning());

  state.turn_on().set_brightness(0.25f).set_transition_length(100).perform();
  EXPECT_EQ(output.transition_creations, 1u);
}

TEST(LightTransitionTransformer, ResetsColorModeChangeStateOnReuse) {
  InspectableTransition transformer;
  LightColorValues start;
  LightColorValues target;
  start.set_color_mode(ColorMode::RGB);
  target.set_color_mode(ColorMode::COLOR_TEMPERATURE);
  transformer.setup(start, target, 100);
  ASSERT_TRUE(transformer.changing_color_mode());

  target.set_color_mode(ColorMode::RGB);
  transformer.setup(start, target, 100);
  EXPECT_FALSE(transformer.changing_color_mode());
}

}  // namespace esphome::light::testing
