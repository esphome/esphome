#pragma once

#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/light_output.h"

#include "../m5stack_8angle.h"

#ifdef USE_M5STACK_8ANGLE_RGB

namespace esphome::m5stack_8angle {

static const uint8_t M5STACK_8ANGLE_NUM_LEDS = 9;
static const uint8_t M5STACK_8ANGLE_BYTES_PER_LED = 4;
static const uint8_t M5STACK_8ANGLE_MAX_BRIGHTNESS = 100;

class M5Stack8AngleLightOutput final : public light::BufferedAddressableLight, public Parented<M5Stack8AngleComponent> {
 public:
  M5Stack8AngleLightOutput()
      : BufferedAddressableLight({0, 1, 2, light::ChannelColors::RESERVED_WHITE}, M5STACK_8ANGLE_NUM_LEDS) {
    this->internal_accessor_.color_data = this->color_data_;
    this->internal_accessor_.effect_data = this->effect_data_;
    memset(this->color_data_, 0xFF, M5STACK_8ANGLE_NUM_LEDS * M5STACK_8ANGLE_BYTES_PER_LED);
    this->accessor_ = &this->internal_accessor_;
  }

  void write_state(light::LightState *state) override;

 protected:
  uint8_t color_data_[M5STACK_8ANGLE_NUM_LEDS * M5STACK_8ANGLE_BYTES_PER_LED];
  uint8_t effect_data_[M5STACK_8ANGLE_NUM_LEDS] = {};
};

class M5Stack8AngleRGBChannelLightOutput final : public light::LightOutput, public Parented<M5Stack8AngleComponent> {
 public:
  explicit M5Stack8AngleRGBChannelLightOutput(uint8_t led) : led_(led) {}

  light::LightTraits get_traits() override;
  void write_state(light::LightState *state) override;

 protected:
  uint8_t led_;
};

}  // namespace esphome::m5stack_8angle

#endif
