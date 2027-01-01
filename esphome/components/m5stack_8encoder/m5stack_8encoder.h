#pragma once

#include "esphome/core/component.h"
#include "esphome/components/i2c/i2c.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#include <array>
#include <cstdint>
#include <climits>
#include <cstddef>

namespace esphome::m5stack_8encoder {

#ifdef USE_SENSOR
class M5Stack8EncoderSensor final : public sensor::Sensor {
 public:
  void set_min_value(int32_t value) { this->min_value_ = value; }
  void set_max_value(int32_t value) { this->max_value_ = value; }
  void set_initial_value(int32_t value) { this->value_ = value; }
  void set_publish_initial_value(bool value) { this->publish_initial_value_ = value; }
  void process_count(uint32_t count);
  void reset_baseline() { this->has_baseline_ = false; }

 protected:
  uint32_t previous_count_{0};
  int32_t value_{0};
  int32_t min_value_{INT32_MIN};
  int32_t max_value_{INT32_MAX};
  bool has_baseline_{false};
  bool initialized_{false};
  bool publish_initial_value_{false};
};
#endif

class M5Stack8Encoder final : public Component, public i2c::I2CDevice {
 public:
  void setup() override;
  void loop() override;
  void update();
  void set_update_interval(uint32_t value) { this->update_interval_ = value; }
  void dump_config() override;
#ifdef USE_SENSOR
  void set_encoder(uint8_t channel, M5Stack8EncoderSensor *encoder) { this->encoders_[channel] = encoder; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_button(uint8_t channel, binary_sensor::BinarySensor *button) { this->buttons_[channel] = button; }
  SUB_BINARY_SENSOR(switch)
#endif

 protected:
  // The vendor protocol ends the register selection with STOP before reading.
  bool read_register_(uint8_t reg, uint8_t *data, size_t len);
#ifdef USE_SENSOR
  std::array<M5Stack8EncoderSensor *, 8> encoders_{};
#endif
#ifdef USE_BINARY_SENSOR
  std::array<binary_sensor::BinarySensor *, 8> buttons_{};
  std::array<bool, 8> button_initialized_{};
  bool switch_initialized_{false};
#endif
  uint32_t update_interval_{20};
  uint32_t last_update_{0};
  uint8_t firmware_version_{0};
  bool firmware_known_{false};
  uint8_t invalid_button_values_[8]{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  uint8_t invalid_switch_value_{0xFF};
};

}  // namespace esphome::m5stack_8encoder
