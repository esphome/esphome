#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_gcls002 {

#define XIAOMI_GCLS002_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(moisture, "Moisture") \
  SENSOR(conductivity, "Conductivity") \
  SENSOR(illuminance, "Illuminance")

class XiaomiGCLS002 final : public xiaomi_ble::XiaomiDevice {
  SUB_SENSORS(XIAOMI_GCLS002_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_gcls002
