#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

namespace esphome::inkbird_ibsth1_mini {

#define INKBIRD_IBSTH1_MINI_SUB_SENSORS(X) \
  X(temperature, "Temperature") \
  X(external_temperature, "External Temperature") \
  X(humidity, "Humidity") \
  X(battery_level, "Battery Level")

class InkbirdIbstH1Mini final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS(INKBIRD_IBSTH1_MINI_SUB_SENSORS)

 public:
  void set_address(uint64_t address) { address_ = address; }

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;

  void dump_child_config() override;

 protected:
  uint64_t address_;
};

}  // namespace esphome::inkbird_ibsth1_mini
