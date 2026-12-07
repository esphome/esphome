#pragma once

#include "esphome/components/ble_device_base/ble_device.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::aranet {

class Aranet final : public ble_device_base::ESPBTDeviceListener {
 public:
  explicit Aranet(uint64_t address) : address_(address) {}

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;
  void dump_child_config() override;

 protected:
  static constexpr uint8_t WARNED_INVALID_LENGTH = 1 << 0;
  static constexpr uint8_t WARNED_INTEGRATION_DISABLED = 1 << 1;
  static constexpr uint8_t WARNED_UNSUPPORTED_TYPE = 1 << 2;

  // Small state first so it fills the padding before the first pointer
  uint16_t last_measurement_counter_{0x100};  // Out of range of the 8-bit counter until the first measurement
  uint8_t warned_{0};

  SUB_SENSORS((co2, "Carbon Dioxide"),                         //
              (temperature, "Temperature"),                    //
              (humidity, "Humidity"),                          //
              (pressure, "Pressure"),                          //
              (battery_level, "Battery Level"),                //
              (measurement_interval, "Measurement Interval"),  //
              (measurement_age, "Measurement Age"),            //
              (signal_strength, "Signal Strength"),            //
              (radon, "Radon Concentration"),                  //
              (radiation_rate, "Radiation Dose Rate"),         //
              (radiation_total, "Radiation Total Dose"),       //
              (radiation_duration, "Radiation Dose Duration"))

 protected:
  uint64_t address_;
};

}  // namespace esphome::aranet
