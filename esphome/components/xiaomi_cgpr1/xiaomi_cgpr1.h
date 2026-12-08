#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_cgpr1 {

#define XIAOMI_CGPR1_SUB_SENSORS(SENSOR) \
  SENSOR(battery_level, "Battery Level") \
  SENSOR(illuminance, "Illuminance") \
  SENSOR(idle_time, "Idle Time")

class XiaomiCGPR1 final : public binary_sensor::BinarySensorInitiallyOff, public xiaomi_ble::XiaomiEncryptedDevice {
  SUB_SENSORS(XIAOMI_CGPR1_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_cgpr1
