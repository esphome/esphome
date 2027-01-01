#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "esphome/components/light/light_call.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "light_move_test_helpers.h"

namespace esphome::light::testing {

namespace {

constexpr float COLD_MIREDS = 153.0f;
constexpr float WARM_MIREDS = 500.0f;
constexpr ConstantBrightness MODE_DISABLED = ConstantBrightness::CONSTANT_BRIGHTNESS_DISABLED;
constexpr ConstantBrightness MODE_ENABLED = ConstantBrightness::CONSTANT_BRIGHTNESS_ENABLED;
constexpr ConstantBrightness MODE_PRIORITY = ConstantBrightness::CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY;

// validate_() runs transform_parameters_(), which turns the color temperature into cold/warm white.
class TestableLightCall : public LightCall {
 public:
  using LightCall::LightCall;
  using LightCall::validate_;
};

// Mireds at which the cold channel's linear share is cold_fraction.
float mireds_for(float cold_fraction) { return WARM_MIREDS - cold_fraction * (WARM_MIREDS - COLD_MIREDS); }

class CwwwLight {
 public:
  // Without gamma the light has no gamma table, so all values stay linear.
  explicit CwwwLight(bool gamma) {
    if (gamma)
      this->state.set_gamma_table(&production_gamma_table());
  }

  LightColorValues values(bool on, float brightness, float mireds) {
    TestableLightCall call(&this->state);
    call.set_state(on).set_brightness(brightness).set_color_temperature(mireds);
    return call.validate_();
  }
  void set(bool on, float brightness, float mireds) {
    this->state.current_values = this->values(on, brightness, mireds);
  }

  template<typename T> std::pair<float, float> cwww(T mode) {
    float cold, warm;
    this->state.current_values_as_cwww(&cold, &warm, mode);
    return {cold, warm};
  }

  ColdWarmWhiteOutput output{ColorMode::COLD_WARM_WHITE, COLD_MIREDS, WARM_MIREDS};
  LightState state{&output};
};

}  // namespace

// The bool overloads are the old API: false and true must map onto the disabled and enabled modes,
// and the enabled mode must keep producing the max/sum formula it always had.
TEST(CwwwConstantBrightness, BoolOverloadsMatchModes) {
  CwwwLight light(true);
  for (float brightness : {0.1f, 0.5f, 1.0f}) {
    for (float mireds : {153.0f, 250.0f, 326.5f, 400.0f, 500.0f}) {
      light.set(true, brightness, mireds);
      EXPECT_EQ(light.cwww(false), light.cwww(MODE_DISABLED));
      EXPECT_EQ(light.cwww(true), light.cwww(MODE_ENABLED));

      const auto &v = light.state.current_values;
      const float cw = light.state.gamma_correct_lut(v.get_cold_white());
      const float ww = light.state.gamma_correct_lut(v.get_warm_white());
      const float white = light.state.gamma_correct_lut(v.get_brightness());
      const float sum = cw + ww;
      auto [cold, warm] = light.cwww(MODE_ENABLED);
      EXPECT_EQ(cold, white * std::max(cw, ww) * cw / sum);
      EXPECT_EQ(warm, white * std::max(cw, ww) * ww / sum);
    }
  }
}

TEST(CwwwConstantBrightness, RgbwwForwardsMode) {
  CwwwLight light(true);
  light.set(true, 1.0f, 240.0f);
  for (auto mode : {MODE_DISABLED, MODE_ENABLED, MODE_PRIORITY}) {
    float red, green, blue, cold, warm;
    light.state.current_values_as_rgbww(&red, &green, &blue, &cold, &warm, mode);
    EXPECT_EQ(std::make_pair(cold, warm), light.cwww(mode));
  }
}

// Up to half brightness priority mode gives the same total output at every color temperature,
// twice what the enabled mode gives.
TEST(CwwwConstantBrightness, PriorityIsConstantUpToHalfBrightness) {
  CwwwLight light(false);
  for (float cold_fraction : {0.0f, 0.2f, 0.5f, 0.75f, 1.0f}) {
    light.set(true, 0.5f, mireds_for(cold_fraction));
    auto [cold, warm] = light.cwww(MODE_PRIORITY);
    EXPECT_NEAR(cold + warm, 1.0f, 1e-5f) << cold_fraction;
    EXPECT_NEAR(cold, cold_fraction, 1e-5f);
    auto [enabled_cold, enabled_warm] = light.cwww(MODE_ENABLED);
    EXPECT_NEAR(enabled_cold + enabled_warm, 0.5f, 1e-5f);
  }
}

// At full brightness the color temperature wins: the stronger channel is full and the ratio is kept.
TEST(CwwwConstantBrightness, PriorityFullBrightnessKeepsRatio) {
  struct Case {
    float cold_fraction, cold, warm;
  };
  for (const auto &c : {Case{0.5f, 1.0f, 1.0f}, Case{1.0f, 1.0f, 0.0f}, Case{0.0f, 0.0f, 1.0f},
                        Case{0.75f, 1.0f, 1.0f / 3.0f}, Case{0.25f, 1.0f / 3.0f, 1.0f}}) {
    CwwwLight light(false);
    light.set(true, 1.0f, mireds_for(c.cold_fraction));
    auto [cold, warm] = light.cwww(MODE_PRIORITY);
    EXPECT_NEAR(cold, c.cold, 1e-5f) << c.cold_fraction;
    EXPECT_NEAR(warm, c.warm, 1e-5f) << c.cold_fraction;
  }
}

// With gamma the balance works on linear output: half of the linear brightness
// (0.5^(1/2.8) on the slider) sums to full output, split by the linear color temperature fractions.
TEST(CwwwConstantBrightness, PriorityBalancesLinearOutputWithGamma) {
  CwwwLight light(true);
  for (float cold_fraction : {0.0f, 0.2f, 0.5f, 0.75f, 1.0f}) {
    light.set(true, std::pow(0.5f, 1.0f / 2.8f), mireds_for(cold_fraction));
    auto [cold, warm] = light.cwww(MODE_PRIORITY);
    EXPECT_NEAR(cold + warm, 1.0f, 1e-2f) << cold_fraction;
    EXPECT_NEAR(cold / (cold + warm), cold_fraction, 1e-2f) << cold_fraction;
  }
}

TEST(CwwwConstantBrightness, OffOrDarkGivesZero) {
  CwwwLight light(true);
  for (auto [on, brightness] : {std::pair{false, 1.0f}, std::pair{true, 0.0f}}) {
    light.set(on, brightness, 326.5f);
    for (auto mode : {MODE_ENABLED, MODE_PRIORITY})
      EXPECT_EQ(light.cwww(mode), std::make_pair(0.0f, 0.0f));
  }
}

// An interlocked RGBWW light in RGB mode has its white channels off.
TEST(CwwwConstantBrightness, NoWhiteChannelsInRgbMode) {
  CwwwLight light(true);
  LightColorValues values;
  values.set_color_mode(ColorMode::RGB);
  values.set_state(true);
  values.set_brightness(1.0f);
  light.state.current_values = values;
  EXPECT_EQ(light.cwww(MODE_PRIORITY), std::make_pair(0.0f, 0.0f));
}

// Midway through a cold to warm transition both stored channels are 0.5 before gamma. Priority
// drives each at gamma(0.5), twice what the enabled mode gives. Both are well below the settled
// output: the transition interpolates the stored channels, so constant output only holds once the
// color temperature has settled.
TEST(CwwwConstantBrightness, PriorityTransitionMidpoint) {
  CwwwLight light(true);
  auto start = light.values(true, 1.0f, COLD_MIREDS);
  auto end = light.values(true, 1.0f, WARM_MIREDS);
  light.state.current_values = LightColorValues::lerp(start, end, 0.5f);
  auto [cold, warm] = light.cwww(MODE_PRIORITY);
  EXPECT_NEAR(cold, std::pow(0.5f, 2.8f), 1e-3f);
  EXPECT_FLOAT_EQ(cold, warm);
  EXPECT_FLOAT_EQ(cold, 2.0f * light.cwww(MODE_ENABLED).first);
}

}  // namespace esphome::light::testing
