#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/sensirion_common/i2c_sensirion.h"

namespace esphome::sfa30 {

#define SFA30_SUB_SENSORS(SENSOR) \
  SENSOR(formaldehyde, "Formaldehyde") \
  SENSOR(humidity, "Humidity") \
  SENSOR(temperature, "Temperature")

class SFA30Component final : public PollingComponent, public sensirion_common::SensirionI2CDevice {
  SUB_SENSORS(SFA30_SUB_SENSORS)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  char device_marking_[32] = {0};
};

}  // namespace esphome::sfa30
