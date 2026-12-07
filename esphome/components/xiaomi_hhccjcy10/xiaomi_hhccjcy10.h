#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

namespace esphome::xiaomi_hhccjcy10 {

class XiaomiHHCCJCY10 final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS((temperature, "Temperature"),    //
              (moisture, "Moisture"),          //
              (conductivity, "Conductivity"),  //
              (illuminance, "Illuminance"),    //
              (battery_level, "Battery Level"))

 public:
  void set_address(uint64_t address) { this->address_ = address; }

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;

  void dump_child_config() override;

 protected:
  uint64_t address_;
};

}  // namespace esphome::xiaomi_hhccjcy10
