#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::mmc5983 {

#define MMC5983_SUB_SENSORS(SENSOR) \
  SENSOR(field_strength_x, "X") \
  SENSOR(field_strength_y, "Y") \
  SENSOR(field_strength_z, "Z")

class MMC5983Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(MMC5983_SUB_SENSORS)

 public:
  void update() override;
  void setup() override;
  void dump_config() override;
};

}  // namespace esphome::mmc5983
