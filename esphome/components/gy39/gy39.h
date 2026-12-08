#pragma once

#include "esphome/core/component.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::gy39 {

#define GY39_SUB_SENSORS(X) \
  X(illuminance, "Illuminance") \
  X(temperature, "Temperature") \
  X(pressure, "Pressure") \
  X(humidity, "Humidity") \
  X(altitude, "Altitude")

class GY39 final : public i2c::I2CDevice, public PollingComponent {
 public:
  SUB_SENSORS(GY39_SUB_SENSORS)

  void setup() override;
  void update() override;
  void dump_config() override;
};

}  // namespace esphome::gy39
