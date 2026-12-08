#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_lywsd02 {

#define XIAOMI_LYWSD02_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity") \
  SENSOR(battery_level, "Battery Level")

class XiaomiLYWSD02 final : public xiaomi_ble::XiaomiDevice {
  SUB_SENSORS(XIAOMI_LYWSD02_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_lywsd02
