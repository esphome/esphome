#pragma once

#include "../emc2101.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

namespace esphome::emc2101 {

#define EMC2101_SUB_SENSORS(SENSOR) \
  SENSOR(internal_temperature, "Internal temperature") \
  SENSOR(external_temperature, "External temperature") \
  SENSOR(speed, "Speed") \
  SENSOR(duty_cycle, "Duty cycle")

/// This class exposes the EMC2101 sensors.
class EMC2101Sensor final : public PollingComponent {
 public:
  EMC2101Sensor(Emc2101Component *parent) : parent_(parent) {}
  /** Used by ESPHome framework. */
  void dump_config() override;
  /** Used by ESPHome framework. */
  void update() override;

  SUB_SENSORS(EMC2101_SUB_SENSORS)

 protected:
  Emc2101Component *parent_;
};

}  // namespace esphome::emc2101
