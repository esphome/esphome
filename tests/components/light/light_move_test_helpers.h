#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include "esphome/components/light/esp_color_correction.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/core/hal.h"

// Outputs and helpers the light.move tests share
namespace esphome::light::testing {

/// A gamma table as codegen builds it (generate_gamma_table() in light/__init__.py): non-zero indices are clamped to
/// at least 1, so a low level is not quantised to 0.
inline const GammaTable &production_gamma_table() {
  static const GammaTable TABLE = [] {
    GammaTable table{};
    for (int i = 1; i < 256; i++)
      table.lut[i] =
          static_cast<uint16_t>(std::max(1L, std::min(65535L, std::lround(std::pow(i / 255.0, 2.8) * 65535.0))));
    table.gamma_x100 = 280;
    return table;
  }();
  return TABLE;
}

class BrightnessOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::BRIGHTNESS});
    return traits;
  }
  void write_state(LightState *state) override {}
};

// Records the RGB levels of each write
class RgbOutput : public LightOutput {
 public:
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({ColorMode::RGB});
    return traits;
  }
  void write_state(LightState *state) override { state->current_values_as_rgb(&this->red, &this->green, &this->blue); }
  float red{NAN};
  float green{NAN};
  float blue{NAN};
};

// Records the cold and warm white levels of each write
class ColdWarmWhiteOutput : public LightOutput {
 public:
  explicit ColdWarmWhiteOutput(ColorMode mode, float min_mireds = 153.0f, float max_mireds = 500.0f,
                               bool constant_brightness = false)
      : mode_(mode), min_mireds_(min_mireds), max_mireds_(max_mireds), constant_brightness_(constant_brightness) {}
  LightTraits get_traits() override {
    LightTraits traits;
    traits.set_supported_color_modes({this->mode_});
    traits.set_min_mireds(this->min_mireds_);
    traits.set_max_mireds(this->max_mireds_);
    return traits;
  }
  void write_state(LightState *state) override {
    state->current_values_as_cwww(&this->cold, &this->warm, this->constant_brightness_);
  }
  float cold{NAN};
  float warm{NAN};

 protected:
  ColorMode mode_;
  float min_mireds_;
  float max_mireds_;
  bool constant_brightness_;
};

class PublishListener : public LightRemoteValuesListener {
 public:
  void on_light_remote_values_update() override { this->published++; }
  int published{0};
};

// Turn the light on at `brightness` and write it, so no change is pending
inline void turn_on_at(LightState &state, float brightness) {
  state.make_call().set_state(true).set_brightness(brightness).set_transition_length(0).perform();
  state.loop();
}

// Turn the light on at a color temperature, at `brightness` or the one it has, and write it
inline void turn_on_ct(LightState &state, float brightness, float mireds) {
  state.make_call()
      .set_state(true)
      .set_brightness(brightness)
      .set_color_temperature(mireds)
      .set_transition_length(0)
      .perform();
  state.loop();
}
inline void turn_on_ct(LightState &state, float mireds) {
  state.make_call().set_state(true).set_color_temperature(mireds).set_transition_length(0).perform();
  state.loop();
}

// Run loop() until the running transition ends
inline void finish(LightState &state) {
  for (int i = 0; i < 400 && state.is_transitioning(); i++) {
    delay(5);
    state.loop();
  }
  ASSERT_FALSE(state.is_transitioning());
}

// Let a transition of 1 s make some progress
inline void wait_a_little(LightState &state) {
  delay(40);
  state.loop();
}

}  // namespace esphome::light::testing
