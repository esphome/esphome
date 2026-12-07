#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_hhccjcy01 {

class XiaomiHHCCJCY01 final : public xiaomi_ble::XiaomiDevice {
  SUB_SENSORS((temperature, "Temperature"),    //
              (moisture, "Moisture"),          //
              (conductivity, "Conductivity"),  //
              (illuminance, "Illuminance"),    //
              (battery_level, "Battery Level"))

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_hhccjcy01
