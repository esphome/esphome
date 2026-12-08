#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_wx08zm {

#define XIAOMI_WX08ZM_SUB_SENSORS(SENSOR) \
  SENSOR(tablet, "Tablet Resource") \
  SENSOR(battery_level, "Battery Level")

class XiaomiWX08ZM final : public binary_sensor::BinarySensorInitiallyOff, public xiaomi_ble::XiaomiDevice {
  SUB_SENSORS(XIAOMI_WX08ZM_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_wx08zm
