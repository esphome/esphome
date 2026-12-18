#include "m5stack_unit_4encoder_motor_light.h"

#include <cmath>

#include "esphome/components/light/light_state.h"

namespace esphome::m5stack_unit_4encoder_motor {

void M5StackUnit4EncoderMotorLight::write_state(light::LightState *state) {
  float red, green, blue;
  state->current_values_as_rgb(&red, &green, &blue);
  auto to_byte = [](float value) { return static_cast<uint8_t>(lroundf(value * 255.0f)); };
  this->parent_->write_rgb(to_byte(red), to_byte(green), to_byte(blue));
}

}  // namespace esphome::m5stack_unit_4encoder_motor
