#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::hdc2010 {

class HDC2010Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS((temperature, "Temperature"), (humidity, "Humidity"))

 public:
  /// Setup the sensor and check for connection.
  void setup() override;
  void dump_config() override;
  /// Retrieve the latest sensor values. This operation takes approximately 16ms.
  void update() override;

  /// Read the temperature in °C, or NAN when the I2C read fails.
  float read_temp();

  /// Read the relative humidity in %, or NAN when the I2C read fails.
  float read_humidity();
};

}  // namespace esphome::hdc2010
