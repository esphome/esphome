#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/sensirion_common/i2c_sensirion.h"
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

#include <cinttypes>

namespace esphome::sht4x {

class SHT4XComponent final : public PollingComponent, public sensirion_common::SensirionI2CDevice {
  SUB_SENSORS((temperature, "Temperature"), (humidity, "Humidity"))
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(serial_number)
#endif

 public:
  /// Heater interval in ms (0 = heater off), measurement command and heater command, worked out in codegen.
  SHT4XComponent(uint32_t heater_interval, uint8_t measure_command, uint8_t heater_command)
      : heater_interval_(heater_interval), measure_command_(measure_command), heater_command_(heater_command) {}

  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  void read_serial_number_();

  uint32_t heater_interval_;
  uint32_t last_heater_millis_{0};
  uint32_t serial_number_;
  uint8_t measure_command_;
  uint8_t heater_command_;
};

}  // namespace esphome::sht4x
