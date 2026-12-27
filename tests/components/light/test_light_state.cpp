#include <gtest/gtest.h>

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

class FlaggedTransition final : public LightTransitionTransformer {
 public:
  explicit FlaggedTransition(bool reusable) : reusable_(reusable) {}
  bool can_reuse() const override { return this->reusable_; }

 protected:
  bool reusable_;
};

class CountingTransitionOutput final : public BrightnessOutput {
 public:
  explicit CountingTransitionOutput(bool reusable = true) : reusable_(reusable) {}
  std::unique_ptr<LightTransformer> create_default_transition() override {
    this->transition_creations++;
    return make_unique<FlaggedTransition>(this->reusable_);
  }
  uint32_t transition_creations{0};

 protected:
  bool reusable_;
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

struct ReuseCase {
  const char *name;
  bool reusable;
  uint32_t creations_after_retarget;
  uint32_t creations_after_restart;
};

class LightStateTransitionReuse : public ::testing::TestWithParam<ReuseCase> {};

TEST_P(LightStateTransitionReuse, CreatesTransformersOnlyWhenNotReusable) {
  const auto &param = GetParam();
  CountingTransitionOutput output(param.reusable);
  LightState state(&output);
  state.setup();
  state.loop();

  state.turn_on().set_brightness(0.5f).set_transition_length(100).perform();
  ASSERT_EQ(output.transition_creations, 1u);
  state.turn_on().set_brightness(0.75f).set_transition_length(100).perform();
  EXPECT_EQ(output.transition_creations, param.creations_after_retarget);

  for (int i = 0; i < 30 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }
  ASSERT_FALSE(state.is_transitioning());

  state.turn_on().set_brightness(0.25f).set_transition_length(100).perform();
  EXPECT_EQ(output.transition_creations, param.creations_after_restart);
}

INSTANTIATE_TEST_SUITE_P(LightStateTransitions, LightStateTransitionReuse,
                         ::testing::Values(ReuseCase{"Reusable", true, 1, 1}, ReuseCase{"NotReusable", false, 2, 3}),
                         [](const ::testing::TestParamInfo<ReuseCase> &info) { return info.param.name; });

TEST(LightStateTransitions, KeepsCachedTransformerAcrossFlash) {
  CountingTransitionOutput output;
  LightState state(&output);
  state.setup();
  state.loop();

  state.turn_on().set_brightness(0.25f).set_transition_length(100).perform();
  ASSERT_EQ(output.transition_creations, 1u);

  state.turn_on().set_brightness(0.5f).set_flash_length(50).perform();
  ASSERT_EQ(output.transition_creations, 2u);

  state.turn_on().set_brightness(0.75f).set_transition_length(100).perform();
  EXPECT_EQ(output.transition_creations, 2u);
}

TEST(LightTransitionTransformer, ResetsColorModeChangeStateOnReuse) {
  InspectableTransition transformer;
  EXPECT_TRUE(transformer.can_reuse());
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
