#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_lywsd03mmc {

#define XIAOMI_LYWSD03MMC_SUB_SENSORS(X) \
  X(temperature, "Temperature") \
  X(humidity, "Humidity") \
  X(battery_level, "Battery Level")

class XiaomiLYWSD03MMC final : public xiaomi_ble::XiaomiEncryptedDevice {
  SUB_SENSORS(XIAOMI_LYWSD03MMC_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_lywsd03mmc
