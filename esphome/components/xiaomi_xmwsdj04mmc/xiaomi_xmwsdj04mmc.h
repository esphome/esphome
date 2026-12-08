#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_xmwsdj04mmc {

#define XIAOMI_XMWSDJ04MMC_SUB_SENSORS(X) \
  X(temperature, "Temperature") \
  X(humidity, "Humidity") \
  X(battery_level, "Battery Level")

class XiaomiXMWSDJ04MMC final : public xiaomi_ble::XiaomiEncryptedDevice {
  SUB_SENSORS(XIAOMI_XMWSDJ04MMC_SUB_SENSORS)

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_xmwsdj04mmc
