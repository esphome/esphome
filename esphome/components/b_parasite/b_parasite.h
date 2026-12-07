#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

namespace esphome::b_parasite {

class BParasite final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS((battery_voltage, "Battery Voltage"),  //
              (temperature, "Temperature"),          //
              (humidity, "Humidity"),                //
              (moisture, "Soil Moisture"),           //
              (illuminance, "Illuminance"))

 public:
  void set_address(uint64_t address) { address_ = address; };
  void set_bindkey(const std::string &bindkey);

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;
  void dump_child_config() override;

 protected:
  // The received advertisement packet contains an unsigned 4 bits wrap-around counter
  // for deduplicating messages.
  int8_t last_processed_counter_ = -1;
  uint64_t address_;
};

}  // namespace esphome::b_parasite
