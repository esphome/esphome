#pragma once

#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::ccs811 {

#define CCS811_SUB_SENSORS(SENSOR) \
  SENSOR(eco2, "CO2 Sensor") \
  SENSOR(tvoc, "TVOC Sensor")

class CCS811Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(CCS811_SUB_SENSORS)
  SUB_TEXT_SENSOR(version)
  // Input sensors for humidity and temperature compensation
  SUB_SENSOR(humidity)
  SUB_SENSOR(temperature)

 public:
  void set_baseline(uint16_t baseline) { baseline_ = baseline; }

  /// Setup the sensor and test for a connection.
  void setup() override;
  /// Schedule temperature+pressure readings.
  void update() override;

  void dump_config() override;

 protected:
  optional<uint8_t> read_status_() { return this->read_byte(0x00); }
  bool status_has_error_() { return this->read_status_().value_or(1) & 1; }
  bool status_app_is_valid_() { return this->read_status_().value_or(0) & (1 << 4); }
  bool status_has_data_() { return this->read_status_().value_or(0) & (1 << 3); }
  void send_env_data_();

  optional<uint16_t> baseline_{};
};

}  // namespace esphome::ccs811
