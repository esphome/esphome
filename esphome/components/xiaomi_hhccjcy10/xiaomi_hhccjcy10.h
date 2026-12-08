#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

namespace esphome::xiaomi_hhccjcy10 {

#define XIAOMI_HHCCJCY10_SUB_SENSORS(X) \
  X(temperature, "Temperature") \
  X(moisture, "Moisture") \
  X(conductivity, "Conductivity") \
  X(illuminance, "Illuminance") \
  X(battery_level, "Battery Level")

class XiaomiHHCCJCY10 final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS(XIAOMI_HHCCJCY10_SUB_SENSORS)

 public:
  void set_address(uint64_t address) { this->address_ = address; }

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;

  void dump_child_config() override;

 protected:
  uint64_t address_;
};

}  // namespace esphome::xiaomi_hhccjcy10
