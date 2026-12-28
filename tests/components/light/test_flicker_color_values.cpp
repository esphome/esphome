#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include "esphome/components/light/color_mode.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/components/light/light_traits.h"
#include "esphome/components/light/base_light_effects.h"

namespace esphome::light::testing {

namespace {

constexpr float COLD_MIRED = 153.0f;
constexpr float WARM_MIRED = 500.0f;

class FlickerOutput : public LightOutput {
 public:
  explicit FlickerOutput(ColorMode mode) : mode_(mode) {}
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({this->mode_});
    traits.set_min_mireds(COLD_MIRED);
    traits.set_max_mireds(WARM_MIRED);
    return traits;
  }
  void write_state(LightState *state) override {}

 protected:
  ColorMode mode_;
};

// Runs a few steps of the effect on a light that is on in the given mode and returns the largest brightness change
// seen. Any single step can land back on the starting brightness, so the check looks at every step.
float flicker(LightState &state, ColorMode mode) {
  state.current_values.set_color_mode(mode);
  state.current_values.set_state(true);
  state.current_values.set_brightness(0.5f);
  state.remote_values = state.current_values;
  FlickerLightEffect effect("Flicker");
  effect.set_alpha(0.95f);
  effect.set_intensity(0.015f);
  effect.init_internal(&state);
  effect.start();
  float largest_change = 0.0f;
  for (int i = 0; i < 5; i++) {
    effect.apply();
    largest_change = std::max(largest_change, std::fabs(state.current_values.get_brightness() - 0.5f));
  }
  return largest_change;
}

class FlickerColorTemperature : public ::testing::TestWithParam<ColorMode> {};

}  // namespace

TEST_P(FlickerColorTemperature, KeepsTheColorTemperature) {
  FlickerOutput output(GetParam());
  LightState state(&output);
  state.current_values.set_color_temperature(WARM_MIRED);

  flicker(state, GetParam());

  EXPECT_FLOAT_EQ(state.current_values.get_color_temperature(), WARM_MIRED);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_temperature(), WARM_MIRED);
}

INSTANTIATE_TEST_SUITE_P(TemperatureModes, FlickerColorTemperature,
                         ::testing::Values(ColorMode::COLOR_TEMPERATURE, ColorMode::RGB_COLOR_TEMPERATURE,
                                           ColorMode::COLD_WARM_WHITE, ColorMode::RGB_COLD_WARM_WHITE));

TEST(FlickerColorBrightness, KeepsTheColorBrightness) {
  FlickerOutput output(ColorMode::RGB_WHITE);
  LightState state(&output);
  state.current_values.set_color_brightness(0.25f);

  flicker(state, ColorMode::RGB_WHITE);

  EXPECT_FLOAT_EQ(state.current_values.get_color_brightness(), 0.25f);
  EXPECT_FLOAT_EQ(state.remote_values.get_color_brightness(), 0.25f);
}

TEST(FlickerColorBrightness, StillFlickersTheBrightness) {
  FlickerOutput output(ColorMode::BRIGHTNESS);
  LightState state(&output);

  const float largest_change = flicker(state, ColorMode::BRIGHTNESS);

  EXPECT_TRUE(state.current_values.is_on());
  EXPECT_GT(largest_change, 0.0f);
  EXPECT_LT(largest_change, 0.1f);
}

}  // namespace esphome::light::testing
