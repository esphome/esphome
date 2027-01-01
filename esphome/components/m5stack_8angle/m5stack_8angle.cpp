#include "m5stack_8angle.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::m5stack_8angle {

ESPHOME_LOG_TAG(TAG, "m5stack_8angle");

i2c::ErrorCode M5Stack8AngleComponent::read_register_with_stop_(uint8_t a_register, uint8_t *data, size_t len) {
  // The Unit 8Angle does not accept a repeated START between register
  // selection and the read. Send STOP after the register write, then start
  // a separate read transaction.
  auto err = this->write(&a_register, 1);
  if (err != i2c::ERROR_OK)
    return err;
  return this->read(data, len);
}

void M5Stack8AngleComponent::setup() {
#ifdef USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS
  // The virtual controller owns initialization and retries; avoid extra bus traffic.
  if (this->virtual_lights_enabled_)
    return;
#endif
  i2c::ErrorCode err;

  err = this->read(nullptr, 0);
  if (err != i2c::NO_ERROR) {
    ESP_LOGE(TAG, "I2C error %02X", err);
    this->mark_failed();
    return;
  };

  err = this->read_register_with_stop_(M5STACK_8ANGLE_REGISTER_FW_VERSION, &this->fw_version_, 1);
  if (err != i2c::NO_ERROR) {
    ESP_LOGE(TAG, "I2C error %02X", err);
    this->mark_failed();
    return;
  };
}

void M5Stack8AngleComponent::dump_config() {
#ifdef USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS
  if (this->virtual_lights_enabled_) {
    ESP_LOGCONFIG(TAG, "M5Stack 8Angle virtual light mode");
    LOG_I2C_DEVICE(this);
    return;
  }
#endif
  ESP_LOGCONFIG(TAG,
                "M5STACK_8ANGLE:\n"
                "  Firmware version: %d",
                this->fw_version_);
  LOG_I2C_DEVICE(this);
}

float M5Stack8AngleComponent::read_knob_pos(uint8_t channel, AnalogBits bits) {
  int32_t raw_pos = this->read_knob_pos_raw(channel, bits);
  if (raw_pos == -1) {
    return NAN;
  }
  return (float) raw_pos / ((1 << bits) - 1);
}

int32_t M5Stack8AngleComponent::read_knob_pos_raw(uint8_t channel, AnalogBits bits) {
  uint16_t knob_pos = 0;
  i2c::ErrorCode err;
  if (bits == BITS_8) {
    err = this->read_register_with_stop_(M5STACK_8ANGLE_REGISTER_ANALOG_INPUT_8B + channel, (uint8_t *) &knob_pos, 1);
  } else if (bits == BITS_12) {
    err = this->read_register_with_stop_(M5STACK_8ANGLE_REGISTER_ANALOG_INPUT_12B + (channel * 2),
                                         (uint8_t *) &knob_pos, 2);
  } else {
    ESP_LOGE(TAG, "Invalid number of bits: %d", bits);
    return -1;
  }
  if (err == i2c::NO_ERROR) {
    return knob_pos;
  } else {
    return -1;
  }
}

int8_t M5Stack8AngleComponent::read_switch() {
  uint8_t out;
  i2c::ErrorCode err = this->read_register_with_stop_(M5STACK_8ANGLE_REGISTER_DIGITAL_INPUT, (uint8_t *) &out, 1);
  if (err == i2c::NO_ERROR) {
    return out ? 1 : 0;
  } else {
    return -1;
  }
}

}  // namespace esphome::m5stack_8angle
