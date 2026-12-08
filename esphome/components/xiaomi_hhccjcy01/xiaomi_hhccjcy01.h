#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_hhccjcy01 {

#define XIAOMI_HHCCJCY01_SUB_SENSORS(X) \
  X(temperature, "Temperature") \
  X(moisture, "Moisture") \
  X(conductivity, "Conductivity") \
  X(illuminance, "Illuminance") \
  X(battery_level, "Battery Level")

class XiaomiHHCCJCY01 final : public xiaomi_ble::XiaomiDevice {
  SUB_SENSORS(XIAOMI_HHCCJCY01_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_hhccjcy01
