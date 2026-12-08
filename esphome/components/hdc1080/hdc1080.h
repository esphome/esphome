#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::hdc1080 {

#define HDC1080_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity")

class HDC1080Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(HDC1080_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;
};

}  // namespace esphome::hdc1080
