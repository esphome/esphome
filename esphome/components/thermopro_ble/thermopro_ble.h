#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

namespace esphome::thermopro_ble {

#define THERMOPRO_BLE_SUB_SENSORS(X) \
  X(signal_strength, "Signal Strength") \
  X(temperature, "Temperature") \
  X(external_temperature, "External Temperature") \
  X(humidity, "Humidity") \
  X(battery_level, "Battery Level")

class ThermoProBLE final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS(THERMOPRO_BLE_SUB_SENSORS)

 public:
  explicit ThermoProBLE(uint64_t address) : address_(address) {}

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;
  void dump_child_config() override;

 protected:
  const uint64_t address_;
};

}  // namespace esphome::thermopro_ble
