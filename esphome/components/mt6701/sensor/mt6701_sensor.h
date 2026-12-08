#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/mt6701/mt6701.h"

namespace esphome::mt6701 {

#define MT6701_SUB_SENSORS(SENSOR) SENSOR(raw_count, "Raw Count")

/// The shaft angle in degrees, with the raw count as an optional sub-sensor
class MT6701Sensor final : public PollingComponent, public Parented<MT6701Component>, public sensor::Sensor {
  SUB_SENSORS(MT6701_SUB_SENSORS)

 public:
  void update() override;
  void dump_config() override;
};

}  // namespace esphome::mt6701
