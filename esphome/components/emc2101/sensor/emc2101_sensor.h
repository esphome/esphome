#pragma once

#include "../emc2101.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

namespace esphome::emc2101 {

/// This class exposes the EMC2101 sensors.
class EMC2101Sensor final : public PollingComponent {
 public:
  EMC2101Sensor(Emc2101Component *parent) : parent_(parent) {}
  /** Used by ESPHome framework. */
  void dump_config() override;
  /** Used by ESPHome framework. */
  void update() override;

  /** Used by ESPHome framework. */
  SUB_SENSORS((internal_temperature, "Internal temperature"),  //
              (external_temperature, "External temperature"),  //
              (speed, "Speed"),                                //
              (duty_cycle, "Duty cycle"))
  /** Used by ESPHome framework. */
  /** Used by ESPHome framework. */
  /** Used by ESPHome framework. */

 protected:
  Emc2101Component *parent_;
};

}  // namespace esphome::emc2101
