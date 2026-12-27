#include <gtest/gtest.h>

#include "esphome/components/light/light_effect.h"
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

class ProbeLightState final : public LightState {
 public:
  using LightState::LightState;
  const LightTransformer *transformer() const { return this->transformer_.get(); }
  size_t next_write_offset() const {
    return reinterpret_cast<const char *>(&this->next_write_) - reinterpret_cast<const char *>(this);
  }
};

class TransformerCheckEffect final : public LightEffect {
 public:
  TransformerCheckEffect(const char *name, LightState *state) : LightEffect(name), light_(state) {}
  void apply() override {
    this->applied++;
    this->applied_while_transforming += this->light_->is_transformer_active();
  }
  int applied{0};
  int applied_while_transforming{0};

 protected:
  LightState *light_;
};

void run_to_end(LightState &state) {
  for (int i = 0; i < 60 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }
  state.loop();
}

// Runs one step of a SequenceCase and returns the brightness remote_values should end at
float run_step(LightState &state, char step, float brightness, float expected_remote) {
  switch (step) {
    case 'T':
      state.turn_on().set_brightness(brightness).set_transition_length(100).perform();
      return brightness;
    case 'I':
      state.turn_on().set_brightness(brightness).set_transition_length(0).perform();
      return brightness;
    case 'F':
      // The flash ends at the values it started from
      state.turn_on().set_brightness(brightness).set_flash_length(50).perform();
      return expected_remote;
    default:
      run_to_end(state);
      return expected_remote;
  }
}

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

// Each character is one step: T starts a transition, I sets the light at once (transition length 0),
// F starts a flash, E runs the loop until the running transition or flash ends.
struct SequenceCase {
  const char *name;
  const char *steps;
  bool reusable;
  uint32_t publish_interval;
  uint32_t creations;
  bool keeps_first_transformer;
};

class LightStateTransitionSequence : public ::testing::TestWithParam<SequenceCase> {};

TEST_P(LightStateTransitionSequence, KeepsTheTransitionInItsSlot) {
  const auto &param = GetParam();
  CountingTransitionOutput output(param.reusable);
  ProbeLightState state(&output);
  state.set_transition_state_publish_interval(param.publish_interval);
  state.setup();
  state.loop();

  // Every sequence starts with a transition, whose transformer is the one to keep
  float expected_remote = run_step(state, param.steps[0], 0.2f, 0.0f);
  const LightTransformer *first = state.transformer();
  float brightness = 0.2f;
  for (const char *step = param.steps + 1; *step != '\0'; step++) {
    brightness += 0.1f;
    expected_remote = run_step(state, *step, brightness, expected_remote);
  }
  run_to_end(state);

  EXPECT_EQ(output.transition_creations, param.creations);
  // A freed transformer's address can come back from the allocator, so only identity is checked
  EXPECT_TRUE(!param.keeps_first_transformer || state.transformer() == first);
  EXPECT_FALSE(state.is_transitioning());
  EXPECT_FALSE(state.is_transformer_active());
  EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), expected_remote);
  // A kept transition does not count as running for an external report
  EXPECT_TRUE(state.set_external_state(state.remote_values));
}

INSTANTIATE_TEST_SUITE_P(LightStateTransitions, LightStateTransitionSequence,
                         ::testing::Values(SequenceCase{"TransitionImmediateTransition", "TIT", true, 0, 1, true},
                                           SequenceCase{"TransitionEndTransition", "TETE", true, 0, 1, true},
                                           SequenceCase{"ImmediateDuringTransitionThenTransition", "TIETE", true, 0, 1,
                                                        true},
                                           SequenceCase{"PublishIntervalEnd", "TETE", true, 20, 1, true},
                                           SequenceCase{"FlashFreesTheKeptTransition", "TEFET", true, 0, 4, false},
                                           SequenceCase{"FlashDuringTransition", "TFET", true, 0, 4, false},
                                           SequenceCase{"NotReusable", "TIT", false, 0, 2, false}),
                         [](const ::testing::TestParamInfo<SequenceCase> &info) { return info.param.name; });

// The running flag shares the existing flag byte after next_write_, so LightState does not grow.
TEST(LightStateLayout, FlagsShareOneByteAtTheEnd) {
  BrightnessOutput output;
  ProbeLightState state(&output);
  const size_t flags_end = state.next_write_offset() + 2;
  const size_t align = alignof(LightState);
  EXPECT_EQ(sizeof(LightState), (flags_end + align - 1) / align * align);
}

TEST(LightStateTransitions, EffectAfterTransitionSeesNoTransformer) {
  CountingTransitionOutput output;
  LightState state(&output);
  TransformerCheckEffect effect("Check", &state);
  LightEffect *effects[] = {&effect};
  state.add_effects(effects, 1);
  state.setup();
  state.loop();

  state.turn_on().set_brightness(0.5f).set_transition_length(100).perform();
  run_to_end(state);
  state.turn_on().set_effect("Check").perform();
  state.loop();

  EXPECT_GT(effect.applied, 0);
  EXPECT_EQ(effect.applied_while_transforming, 0);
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
