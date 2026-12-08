#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_mjyd02yla {

#define XIAOMI_MJYD02YLA_SUB_SENSORS(SENSOR) \
  SENSOR(idle_time, "Idle Time") \
  SENSOR(battery_level, "Battery Level") \
  SENSOR(illuminance, "Illuminance")

class XiaomiMJYD02YLA final : public binary_sensor::BinarySensorInitiallyOff, public xiaomi_ble::XiaomiEncryptedDevice {
  SUB_SENSORS(XIAOMI_MJYD02YLA_SUB_SENSORS)
  SUB_BINARY_SENSOR(light)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_mjyd02yla
