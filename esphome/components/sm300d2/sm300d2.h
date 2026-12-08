#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::sm300d2 {

#define SM300D2_SUB_SENSORS(SENSOR) \
  SENSOR(co2, "CO2") \
  SENSOR(formaldehyde, "Formaldehyde") \
  SENSOR(tvoc, "TVOC") \
  SENSOR(pm_2_5, "PM2.5") \
  SENSOR(pm_10_0, "PM10") \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity")

class SM300D2Sensor final : public PollingComponent, public uart::UARTDevice {
  SUB_SENSORS(SM300D2_SUB_SENSORS)

 public:
  void update() override;
  void dump_config() override;
};

}  // namespace esphome::sm300d2
