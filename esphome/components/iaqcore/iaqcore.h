#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::iaqcore {

#define IAQCORE_SUB_SENSORS(SENSOR) \
  SENSOR(co2, "CO2") \
  SENSOR(tvoc, "TVOC")

class IAQCore final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(IAQCORE_SUB_SENSORS)

 public:
  void setup() override;
  void update() override;
  void dump_config() override;

 protected:
  void publish_nans_();
};

}  // namespace esphome::iaqcore
