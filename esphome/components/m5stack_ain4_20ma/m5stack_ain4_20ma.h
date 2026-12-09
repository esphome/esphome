#pragma once

#include <array>
#include <cmath>
#include <cstdint>

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "const.h"

namespace esphome::m5stack_ain4_20ma {

/// Hub for the M5Stack Unit / Module AIN4-20mA 4-20 mA current loop front end.
///
/// One I2C transaction pair per channel every update; the unit itself performs
/// the ADC averaging and the V/A conversion.
class M5StackAIN420MAComponent final : public PollingComponent, public i2c::I2CDevice {
 public:
  void setup() override;
  void update() override;
  void dump_config() override;

  void set_current_sensor(uint8_t channel, sensor::Sensor *sensor) {
    if (channel < M5STACK_AIN4_20MA_CHANNEL_COUNT)
      this->current_sensors_[channel] = sensor;
  }
  void set_adc_sensor(uint8_t channel, sensor::Sensor *sensor) {
    if (channel < M5STACK_AIN4_20MA_CHANNEL_COUNT)
      this->adc_sensors_[channel] = sensor;
  }

  /// One point calibration: tell the unit the true current (mA) at this moment.
  /// The unit stores a new V/A factor in its own flash; no host state is kept.
  void calibrate(uint8_t channel, float reference_current_ma);

 protected:
  bool log_firmware_version_();
  bool read_u16_le_(uint8_t reg, uint16_t *value);
  bool write_u16_le_(uint8_t reg, uint16_t value);

  std::array<sensor::Sensor *, M5STACK_AIN4_20MA_CHANNEL_COUNT> current_sensors_{};
  std::array<sensor::Sensor *, M5STACK_AIN4_20MA_CHANNEL_COUNT> adc_sensors_{};
  uint32_t calibration_time_{0};
  bool firmware_version_logged_{false};
  bool read_error_warned_{false};
  bool calibration_pending_{false};
  std::array<bool, M5STACK_AIN4_20MA_CHANNEL_COUNT> out_of_range_warned_{};
};

}  // namespace esphome::m5stack_ain4_20ma
