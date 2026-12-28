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

class NoopEffect : public LightEffect {
 public:
  using LightEffect::LightEffect;
  void apply() override {}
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
  std::vector<LightCallerId> published_caller_ids;
  LightCallerId target_reached_caller_id = LightCallerId::LIGHT_CALLER_ID_NONE;
  state.add_remote_values_callback([&]() { published_caller_ids.push_back(state.get_caller_id()); });
  state.add_target_state_reached_callback([&]() { target_reached_caller_id = state.get_caller_id(); });

  state.make_call()
      .set_state(true)
      .set_transition_length(0)
      .set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
      .perform();
  ASSERT_EQ(published_caller_ids.back(), LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_NONE);

  published_caller_ids.clear();
  state.turn_on()
      .set_brightness(0.5f)
      .set_transition_length(100)
      .set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
      .perform();
  ASSERT_TRUE(state.is_transitioning());
  state.publish_state();
  EXPECT_EQ(published_caller_ids.back(), LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_ZIGBEE);

  for (int i = 0; i < 30 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_EQ(target_reached_caller_id, LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_NONE);
}

TEST(LightState, FlashRestoreAndExternalStateDoNotRetainCallerId) {
  BrightnessOutput output;
  LightState state(&output);
  state.setup();
  state.loop();
  std::vector<LightCallerId> published_caller_ids;
  state.add_remote_values_callback([&]() { published_caller_ids.push_back(state.get_caller_id()); });

  state.make_call()
      .set_state(true)
      .set_transition_length(0)
      .set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
      .perform();
  state.loop();
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_NONE);

  LightColorValues imported = state.remote_values;
  imported.set_brightness(0.7f);
  ASSERT_TRUE(state.set_external_state(imported));
  EXPECT_EQ(published_caller_ids.back(), LightCallerId::LIGHT_CALLER_ID_NONE);

  state.loop();
  published_caller_ids.clear();
  state.make_call().set_brightness(0.4f).set_flash_length(50).perform();
  for (int i = 0; i < 40 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }

  ASSERT_FALSE(state.is_transitioning());
  ASSERT_GE(published_caller_ids.size(), 2u);
  EXPECT_EQ(published_caller_ids.back(), LightCallerId::LIGHT_CALLER_ID_NONE);
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_NONE);
}

TEST(LightCall, UntaggedTurnOnDoesNotInheritTransitionCallerId) {
  BrightnessOutput output;
  LightState state(&output);
  NoopEffect effect("Noop");
  LightEffect *effects[] = {&effect};
  state.add_effects(effects, 1);
  state.setup();
  state.loop();

  std::vector<LightCallerId> published_caller_ids;
  state.add_remote_values_callback([&]() { published_caller_ids.push_back(state.get_caller_id()); });

  state.turn_on().set_effect("Noop").set_transition_length(0).perform();
  state.loop();
  ASSERT_EQ(state.get_current_effect_index(), 1u);

  state.turn_on()
      .set_brightness(0.5f)
      .set_transition_length(100)
      .set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
      .perform();
  ASSERT_TRUE(state.is_transitioning());
  ASSERT_EQ(published_caller_ids.back(), LightCallerId::LIGHT_CALLER_ID_ZIGBEE);

  published_caller_ids.clear();
  state.turn_on().perform();

  ASSERT_TRUE(state.is_transitioning());
  ASSERT_FALSE(published_caller_ids.empty());
  EXPECT_EQ(published_caller_ids.back(), LightCallerId::LIGHT_CALLER_ID_NONE);
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
}

}  // namespace esphome::light::testing
