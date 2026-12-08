#pragma once

#include "esphome/components/max170xx/max170xx.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::max17048 {

#define MAX17048_SUB_SENSORS(SENSOR) \
  SENSOR(battery_voltage, "Battery Voltage") \
  SENSOR(battery_level, "Battery Level") \
  SENSOR(rate, "Rate")

class MAX17048Component final : public max170xx::MAX170xxComponent<max170xx::Model::MODEL_MAX17048> {
  SUB_SENSORS(MAX17048_SUB_SENSORS)

 public:
  void dump_config() override;
  void update() override;
};

}  // namespace esphome::max17048
