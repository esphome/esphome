#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/xiaomi_ble/xiaomi_ble.h"

namespace esphome::xiaomi_cgd1 {

class XiaomiCGD1 : public xiaomi_ble::XiaomiEncryptedDevice {
  SUB_SENSORS((temperature, "Temperature"),  //
              (humidity, "Humidity"),        //
              (battery_level, "Battery Level"))

 public:
  void dump_child_config() override;

 protected:
  void publish_result(const xiaomi_ble::XiaomiParseResult &res) override;
};

}  // namespace esphome::xiaomi_cgd1
