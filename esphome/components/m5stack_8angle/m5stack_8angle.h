#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"

namespace esphome::m5stack_8angle {

static constexpr uint8_t M5STACK_8ANGLE_REGISTER_ANALOG_INPUT_12B = 0x00;
static constexpr uint8_t M5STACK_8ANGLE_REGISTER_ANALOG_INPUT_8B = 0x10;
static constexpr uint8_t M5STACK_8ANGLE_REGISTER_DIGITAL_INPUT = 0x20;
static constexpr uint8_t M5STACK_8ANGLE_REGISTER_RGB_24B = 0x30;
static constexpr uint8_t M5STACK_8ANGLE_REGISTER_FW_VERSION = 0xFE;

enum AnalogBits : uint8_t {
  BITS_8 = 8,
  BITS_12 = 12,
};

class M5Stack8AngleComponent final : public i2c::I2CDevice, public Component {
 public:
#ifdef USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS
  void set_virtual_lights_enabled() { this->virtual_lights_enabled_ = true; }
#endif
  void setup() override;
  void dump_config() override;
  float read_knob_pos(uint8_t channel, AnalogBits bits = AnalogBits::BITS_8);
  int32_t read_knob_pos_raw(uint8_t channel, AnalogBits bits = AnalogBits::BITS_8);
  int8_t read_switch();

 protected:
  i2c::ErrorCode read_register_with_stop_(uint8_t a_register, uint8_t *data, size_t len);

  uint8_t fw_version_{0};
#ifdef USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS
  bool virtual_lights_enabled_{false};
#endif
};

}  // namespace esphome::m5stack_8angle
