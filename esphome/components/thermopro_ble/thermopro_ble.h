#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

namespace esphome::thermopro_ble {

class ThermoProBLE final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS((signal_strength, "Signal Strength"),            //
              (temperature, "Temperature"),                    //
              (external_temperature, "External Temperature"),  //
              (humidity, "Humidity"),                          //
              (battery_level, "Battery Level"))

 public:
  explicit ThermoProBLE(uint64_t address) : address_(address) {}

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;
  void dump_child_config() override;

 protected:
  const uint64_t address_;
};

}  // namespace esphome::thermopro_ble
