#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::hyt271 {

#define HYT271_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity")

class HYT271Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(HYT271_SUB_SENSORS)

 public:
  void dump_config() override;
  /// Update the sensor values (temperature+humidity).
  void update() override;
};

}  // namespace esphome::hyt271
