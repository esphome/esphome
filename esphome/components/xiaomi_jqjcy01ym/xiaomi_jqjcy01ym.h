#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_jqjcy01ym {

#define XIAOMI_JQJCY01YM_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity") \
  SENSOR(formaldehyde, "Formaldehyde") \
  SENSOR(battery_level, "Battery Level")

class XiaomiJQJCY01YM final : public xiaomi_ble::XiaomiDevice {
  SUB_SENSORS(XIAOMI_JQJCY01YM_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_jqjcy01ym
