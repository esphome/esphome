#include "m5stack_8angle_light.h"

#include "esphome/components/light/light_color_values.h"
#include "esphome/core/log.h"

#ifdef USE_M5STACK_8ANGLE_RGB

namespace esphome::m5stack_8angle {

ESPHOME_LOG_TAG(TAG, "m5stack_8angle.light");

void M5Stack8AngleLightOutput::write_state(light::LightState *state) {
  for (int i = 0; i < M5STACK_8ANGLE_NUM_LEDS;
       i++) {  // write one LED at a time, otherwise the message will be truncated
    this->parent_->write_register(M5STACK_8ANGLE_REGISTER_RGB_24B + i * M5STACK_8ANGLE_BYTES_PER_LED,
                                  this->internal_accessor_.color_data + i * M5STACK_8ANGLE_BYTES_PER_LED,
                                  M5STACK_8ANGLE_BYTES_PER_LED);
  }
}

light::LightTraits M5Stack8AngleRGBChannelLightOutput::get_traits() {
  light::LightTraits traits;
  traits.set_supported_color_modes({light::ColorMode::RGB});
  return traits;
}

void M5Stack8AngleRGBChannelLightOutput::write_state(light::LightState *state) {
  float red, green, blue;
  state->current_values_as_rgb(&red, &green, &blue);
  uint8_t data[M5STACK_8ANGLE_BYTES_PER_LED] = {light::to_uint8_scale(red), light::to_uint8_scale(green),
                                                light::to_uint8_scale(blue), M5STACK_8ANGLE_MAX_BRIGHTNESS};
  this->parent_->write_register(M5STACK_8ANGLE_REGISTER_RGB_24B + this->led_ * M5STACK_8ANGLE_BYTES_PER_LED, data,
                                sizeof(data));
}

}  // namespace esphome::m5stack_8angle

#endif
