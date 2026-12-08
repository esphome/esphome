#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

namespace esphome::hte501 {

#define HTE501_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity")

/// This class implements support for the hte501 of temperature i2c sensors.
class HTE501Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(HTE501_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;
};

}  // namespace esphome::hte501
