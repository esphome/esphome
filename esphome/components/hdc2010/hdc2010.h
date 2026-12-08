#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::hdc2010 {

#define HDC2010_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity")

class HDC2010Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(HDC2010_SUB_SENSORS)

 public:
  /// Setup the sensor and check for connection.
  void setup() override;
  void dump_config() override;
  /// Retrieve the latest sensor values. This operation takes approximately 16ms.
  void update() override;

  float read_temp();

  float read_humidity();
};

}  // namespace esphome::hdc2010
