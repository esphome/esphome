#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::sm300d2 {

class SM300D2Sensor final : public PollingComponent, public uart::UARTDevice {
  SUB_SENSORS((co2, "CO2"),                    //
              (formaldehyde, "Formaldehyde"),  //
              (tvoc, "TVOC"),                  //
              (pm_2_5, "PM2.5"),               //
              (pm_10_0, "PM10"),               //
              (temperature, "Temperature"),    //
              (humidity, "Humidity"))

 public:
  void update() override;
  void dump_config() override;
};

}  // namespace esphome::sm300d2
