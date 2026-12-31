#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "esphome/components/light/light_effect.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/components/light/transformers.h"
#include "esphome/core/application.h"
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

class MultiModeOutput final : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::RGB, ColorMode::COLD_WARM_WHITE});
    return traits;
  }
  void write_state(LightState *state) override {}
};

class OnOffOutput final : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::ON_OFF});
    return traits;
  }
  void write_state(LightState *state) override { state->current_values_as_binary(&this->is_on); }
  bool is_on{false};
};

class NoopEffect : public LightEffect {
 public:
  using LightEffect::LightEffect;
  void apply() override {}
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

// Like an external transformer: a subclass of the core transition that does not override can_reuse()
class SubclassTransition final : public LightTransitionTransformer {};

class SubclassTransitionOutput final : public BrightnessOutput {
 public:
  std::unique_ptr<LightTransformer> create_default_transition() override {
    this->transition_creations++;
    return make_unique<SubclassTransition>();
  }
  uint32_t transition_creations{0};
};

class ProbeLightState final : public LightState {
 public:
  using LightState::LightState;
  const LightTransformer *transformer() const { return this->transformer_.get(); }
  size_t next_write_offset() const {
    return reinterpret_cast<uintptr_t>(&this->next_write_) - reinterpret_cast<uintptr_t>(this);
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

class SteppedTransition final : public LightTransitionTransformer {
 public:
  // Applies the transition as it stands `elapsed` ms after its start, again if millis() ticked meanwhile
  optional<LightColorValues> apply_at(uint32_t elapsed) {
    uint32_t now;
    optional<LightColorValues> values;
    do {
      now = millis();
      this->start_time_ = now - elapsed;
      values = this->apply();
    } while (millis() != now);
    return values;
  }
};

struct Values {
  ColorMode mode;
  float state;
  float brightness;
  float red;
  float color_temperature;
};

LightColorValues make_values(const Values &v) {
  LightColorValues values;
  values.set_color_mode(v.mode);
  values.set_state(v.state);
  values.set_brightness(v.brightness);
  values.set_red(v.red);
  values.set_color_temperature(v.color_temperature);
  return values;
}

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

TEST(LightState, TransitionPublishScopeDoesNotCoverNestedCalls) {
  BrightnessOutput output;
  LightState state(&output);
  state.set_transition_state_publish_interval(1);
  state.setup();
  state.loop();
  state.turn_on().set_brightness(0.5f).set_transition_length(100).perform();

  std::vector<bool> publish_states;
  bool called_during_publish = false;
  bool restored_after_call = false;
  state.add_remote_values_callback([&]() {
    publish_states.push_back(state.is_transition_publish());
    if (state.is_transition_publish() && !called_during_publish) {
      called_during_publish = true;
      state.turn_on().set_brightness(0.75f).set_transition_length(0).perform();
      restored_after_call = state.is_transition_publish();
    }
  });

  delay(5);
  LoopBlockingGuard clock{nullptr, nullptr, App.get_loop_component_start_time() + 5};
  state.loop();

  ASSERT_EQ(publish_states.size(), 2u);
  EXPECT_TRUE(publish_states[0]);
  EXPECT_FALSE(publish_states[1]);
  EXPECT_TRUE(restored_after_call);
  EXPECT_FALSE(state.is_transition_publish());
  EXPECT_FALSE(state.is_transitioning());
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

TEST(LightState, TaggedFlashKeepsItsCallerIdUntilRestored) {
  BrightnessOutput output;
  LightState state(&output);
  state.setup();
  state.loop();
  state.make_call().set_state(true).set_transition_length(0).perform();
  state.loop();
  std::vector<LightCallerId> published_caller_ids;
  state.add_remote_values_callback([&]() { published_caller_ids.push_back(state.get_caller_id()); });

  state.make_call()
      .set_brightness(0.4f)
      .set_flash_length(50)
      .set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
      .perform();
  ASSERT_TRUE(state.is_transitioning());
  EXPECT_EQ(state.get_caller_id(), LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  for (int i = 0; i < 40 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }

  ASSERT_FALSE(state.is_transitioning());
  // The flash start and its restore both come from the tagged call
  EXPECT_EQ(published_caller_ids,
            (std::vector<LightCallerId>{LightCallerId::LIGHT_CALLER_ID_ZIGBEE, LightCallerId::LIGHT_CALLER_ID_ZIGBEE}));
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

// The build has dimmable lights too; test_light_binary_drops_unsupported_values covers a build without them
TEST(LightStateFlash, SwitchesAnOnOffLightBothWays) {
  OnOffOutput output;
  LightState state(&output);
  state.setup();
  for (const bool is_on : {false, true}) {
    state.make_call().set_state(is_on).perform();
    state.loop();
    ASSERT_EQ(output.is_on, is_on);
    state.make_call().set_state(!is_on).set_flash_length(20).perform();
    state.loop();
    EXPECT_EQ(output.is_on, !is_on);
    run_to_end(state);
    EXPECT_EQ(output.is_on, is_on);
    EXPECT_EQ(state.remote_values.is_on(), is_on);
  }
}

// Until it is first turned on, such a light has no color mode, which is not the same as being an on/off light
TEST(LightStateFlash, FadesBackToALightThatWasNeverOn) {
  MultiModeOutput output;
  LightState state(&output);
  state.set_flash_transition_length(200);
  state.setup();
  state.loop();
  ASSERT_EQ(state.remote_values.get_color_mode(), ColorMode::UNKNOWN);

  state.make_call().set_state(true).set_flash_length(400).perform();
  bool was_full = false;
  bool faded_back = false;
  while (state.is_transitioning()) {
    state.loop();
    float brightness;
    state.current_values.as_brightness(&brightness);
    was_full |= brightness == 1.0f;
    faded_back |= was_full && brightness > 0.0f && brightness < 1.0f;
    delay(5);
  }
  EXPECT_TRUE(was_full);
  EXPECT_TRUE(faded_back);
  EXPECT_FALSE(state.current_values.is_on());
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

TEST(LightStateTransitions, KeepsTheDefaultTransitionAfterItEnds) {
  BrightnessOutput output;
  ProbeLightState state(&output);
  state.setup();
  state.loop();

  state.turn_on().set_brightness(0.5f).set_transition_length(100).perform();
  const LightTransformer *first = state.transformer();
  run_to_end(state);
  ASSERT_EQ(state.transformer(), first);
  EXPECT_TRUE(first->can_reuse());

  state.turn_on().set_brightness(0.25f).set_transition_length(100).perform();
  EXPECT_EQ(state.transformer(), first);
}

TEST(LightStateTransitions, FreesASubclassedTransitionAfterItEnds) {
  SubclassTransitionOutput output;
  ProbeLightState state(&output);
  state.setup();
  state.loop();

  state.turn_on().set_brightness(0.5f).set_transition_length(100).perform();
  ASSERT_NE(state.transformer(), nullptr);
  EXPECT_FALSE(state.transformer()->can_reuse());
  run_to_end(state);
  EXPECT_EQ(state.transformer(), nullptr);

  state.turn_on().set_brightness(0.25f).set_transition_length(100).perform();
  run_to_end(state);
  EXPECT_EQ(output.transition_creations, 2u);
}

// With every option on, the move kind is the ninth flag bit: two flag bytes and the caller IDs follow next_write_.
TEST(LightStateLayout, FlagsAndCallerIdsArePackedAtTheEnd) {
  BrightnessOutput output;
  ProbeLightState state(&output);
  const size_t flags_end = state.next_write_offset() + 3 + 2 * sizeof(LightCallerId);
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

struct TransitionCase {
  const char *name;
  Values start;
  Values target;
  uint32_t elapsed;
  Values expected;
};

class LightTransitionOutput : public ::testing::TestWithParam<TransitionCase> {};

// Expected values were captured from the transformer that stored its end and halfway values, except at the
// halfway point of a color mode change, which is now off.
// Every row runs on a transformer reused after a color mode change that went past halfway.
TEST_P(LightTransitionOutput, MatchesTheReferenceValues) {
  const auto &param = GetParam();
  SteppedTransition transformer;
  transformer.setup(make_values({ColorMode::RGB, 1.0f, 1.0f, 0.5f, 200.0f}),
                    make_values({ColorMode::COLOR_TEMPERATURE, 1.0f, 0.6f, 1.0f, 300.0f}), 1000);
  ASSERT_TRUE(transformer.apply_at(750).has_value());

  transformer.setup(make_values(param.start), make_values(param.target), 1000);
  const optional<LightColorValues> result = transformer.apply_at(param.elapsed);
  ASSERT_TRUE(result.has_value());
  const LightColorValues &values = result.value();

  EXPECT_EQ(values.get_color_mode(), param.expected.mode);
  EXPECT_NEAR(values.get_state(), param.expected.state, 1e-6f);
  EXPECT_NEAR(values.get_brightness(), param.expected.brightness, 1e-6f);
  EXPECT_NEAR(values.get_red(), param.expected.red, 1e-6f);
  EXPECT_NEAR(values.get_color_temperature(), param.expected.color_temperature, 1e-4f);
  // LightState reads the target back, so fading off must not change it
  EXPECT_EQ(transformer.get_target_values(), make_values(param.target));
}

constexpr Values RGB_ON{ColorMode::RGB, 1.0f, 1.0f, 0.5f, 200.0f};
constexpr Values RGB_OFF{ColorMode::RGB, 0.0f, 1.0f, 1.0f, 300.0f};
constexpr Values RGB_DIM_OFF{ColorMode::RGB, 0.0f, 1.0f, 0.2f, 100.0f};
constexpr Values RGB_TARGET{ColorMode::RGB, 1.0f, 0.8f, 1.0f, 300.0f};
constexpr Values RGB_LOW{ColorMode::RGB, 1.0f, 0.2f, 0.5f, 200.0f};
constexpr Values RGB_HIGH{ColorMode::RGB, 1.0f, 0.6f, 1.0f, 300.0f};
constexpr Values CT_TARGET{ColorMode::COLOR_TEMPERATURE, 1.0f, 0.6f, 1.0f, 300.0f};

INSTANTIATE_TEST_SUITE_P(
    LightTransitionTransformer, LightTransitionOutput,
    ::testing::Values(
        // On to off keeps the start color and only fades the brightness
        TransitionCase{"OnToOffStart", RGB_ON, RGB_OFF, 0, {ColorMode::RGB, 1.0f, 1.0f, 0.5f, 200.0f}},
        TransitionCase{"OnToOffQuarter", RGB_ON, RGB_OFF, 250, {ColorMode::RGB, 1.0f, 0.896484375f, 0.5f, 200.0f}},
        TransitionCase{"OnToOffHalf", RGB_ON, RGB_OFF, 500, {ColorMode::RGB, 1.0f, 0.5f, 0.5f, 200.0f}},
        TransitionCase{"OnToOffEnd", RGB_ON, RGB_OFF, 1000, {ColorMode::RGB, 1.0f, 0.0f, 0.5f, 200.0f}},
        // Off to on starts from the target color at zero brightness
        TransitionCase{
            "OffToOnQuarter", RGB_DIM_OFF, RGB_TARGET, 250, {ColorMode::RGB, 1.0f, 0.0828125f, 1.0f, 300.0f}},
        TransitionCase{
            "OffToOnThreeQuarters", RGB_DIM_OFF, RGB_TARGET, 750, {ColorMode::RGB, 1.0f, 0.7171875f, 1.0f, 300.0f}},
        // A color mode change fades off in the start mode, then on in the target mode
        TransitionCase{"ModeChangeStart", RGB_ON, CT_TARGET, 0, {ColorMode::RGB, 1.0f, 1.0f, 0.5f, 200.0f}},
        TransitionCase{"ModeChangeFirstHalf", RGB_ON, CT_TARGET, 250, {ColorMode::RGB, 0.5f, 1.0f, 0.5f, 200.0f}},
        // Halfway and the frames next to it are off, not the start values at full level
        TransitionCase{"ModeChangeBeforeHalfway", RGB_ON, CT_TARGET, 499, {ColorMode::RGB, 0.0f, 1.0f, 0.5f, 200.0f}},
        TransitionCase{"ModeChangeHalfway", RGB_ON, CT_TARGET, 500, {ColorMode::RGB, 0.0f, 1.0f, 0.5f, 200.0f}},
        TransitionCase{
            "ModeChangeAfterHalfway", RGB_ON, CT_TARGET, 501, {ColorMode::COLOR_TEMPERATURE, 0.0f, 0.6f, 1.0f, 300.0f}},
        TransitionCase{
            "ModeChangeSecondHalf", RGB_ON, CT_TARGET, 750, {ColorMode::COLOR_TEMPERATURE, 0.5f, 0.6f, 1.0f, 300.0f}},
        TransitionCase{
            "ModeChangeEnd", RGB_ON, CT_TARGET, 1000, {ColorMode::COLOR_TEMPERATURE, 1.0f, 0.6f, 1.0f, 300.0f}},
        // Same mode, both on: a plain fade between the two
        TransitionCase{
            "PlainQuarter", RGB_LOW, RGB_HIGH, 250, {ColorMode::RGB, 1.0f, 0.24140625f, 0.5517578125f, 210.3515625f}},
        TransitionCase{"PlainHalf", RGB_LOW, RGB_HIGH, 500, {ColorMode::RGB, 1.0f, 0.4f, 0.75f, 250.0f}}),
    [](const ::testing::TestParamInfo<TransitionCase> &info) { return info.param.name; });

struct ShownColorTemperatureCase {
  const char *name;
  ColorMode mode;
  float cold;
  float warm;
  float stored;
  float min_mireds;
  float max_mireds;
  float expected;
};

class LightShownColorTemperature : public ::testing::TestWithParam<ShownColorTemperatureCase> {};

// Not only for moves: other components read the color temperature of cold/warm white channels set directly
TEST_P(LightShownColorTemperature, ComesFromTheChannelMix) {
  const auto &c = GetParam();
  BrightnessOutput output;
  LightState state(&output);
  LightColorValues values;
  values.set_color_mode(c.mode);
  values.set_state(true);
  values.set_brightness(1.0f);
  values.set_color_temperature(c.stored);
  values.set_cold_white(c.cold);
  values.set_warm_white(c.warm);
  EXPECT_NEAR(state.get_shown_color_temperature(values, c.min_mireds, c.max_mireds), c.expected, 0.01f);
}

INSTANTIATE_TEST_SUITE_P(
    LightShownColorTemperatures, LightShownColorTemperature,
    ::testing::Values(
        ShownColorTemperatureCase{"AllCold", ColorMode::COLD_WARM_WHITE, 1.0f, 0.0f, NAN, 153.0f, 500.0f, 153.0f},
        ShownColorTemperatureCase{"AllWarm", ColorMode::COLD_WARM_WHITE, 0.0f, 1.0f, NAN, 153.0f, 500.0f, 500.0f},
        ShownColorTemperatureCase{"EvenMix", ColorMode::COLD_WARM_WHITE, 1.0f, 1.0f, NAN, 153.0f, 500.0f, 326.5f},
        // The stronger channel counts as full, so a dimmed mix shows the same color temperature
        ShownColorTemperatureCase{"DimmedEvenMix", ColorMode::COLD_WARM_WHITE, 0.5f, 0.5f, NAN, 153.0f, 500.0f, 326.5f},
        ShownColorTemperatureCase{"DimmedColdMix", ColorMode::COLD_WARM_WHITE, 0.5f, 0.25f, NAN, 153.0f, 500.0f,
                                  153.0f + 347.0f / 3.0f},
        // The channels win over a stored color temperature they do not match
        ShownColorTemperatureCase{"ChannelsOverStored", ColorMode::COLD_WARM_WHITE, 0.0f, 1.0f, 200.0f, 153.0f, 500.0f,
                                  500.0f},
        ShownColorTemperatureCase{"BothDark", ColorMode::COLD_WARM_WHITE, 0.0f, 0.0f, 250.0f, 153.0f, 500.0f, 250.0f},
        ShownColorTemperatureCase{"NoRange", ColorMode::COLD_WARM_WHITE, 1.0f, 0.0f, 250.0f, 0.0f, 0.0f, 250.0f},
        ShownColorTemperatureCase{"NoChannels", ColorMode::COLOR_TEMPERATURE, 1.0f, 0.0f, 250.0f, 153.0f, 500.0f,
                                  250.0f}),
    [](const ::testing::TestParamInfo<ShownColorTemperatureCase> &info) { return info.param.name; });

}  // namespace esphome::light::testing
