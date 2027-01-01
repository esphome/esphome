#pragma once

#include "esphome/core/helpers.h"
#include "esphome/components/light/light_output.h"
#include "../m5stack_unit_4encoder_motor.h"

namespace esphome::m5stack_unit_4encoder_motor {

/// The unit's RGB LED.
class M5StackUnit4EncoderMotorLight final : public light::LightOutput, public Parented<M5StackUnit4EncoderMotor> {
 public:
  light::LightTraits get_traits() override {
    light::LightTraits traits;
    traits.set_supported_color_modes({light::ColorMode::RGB});
    return traits;
  }
  void write_state(light::LightState *state) override;
};

}  // namespace esphome::m5stack_unit_4encoder_motor
