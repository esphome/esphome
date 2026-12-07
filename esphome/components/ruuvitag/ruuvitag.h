#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"
#include "esphome/components/ruuvi_ble/ruuvi_ble.h"

namespace esphome::ruuvitag {

class RuuviTag final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS((humidity, "Humidity"),                  //
              (temperature, "Temperature"),            //
              (pressure, "Pressure"),                  //
              (acceleration, "Acceleration"),          //
              (acceleration_x, "Acceleration X"),      //
              (acceleration_y, "Acceleration Y"),      //
              (acceleration_z, "Acceleration Z"),      //
              (battery_voltage, "Battery Voltage"),    //
              (tx_power, "TX Power"),                  //
              (movement_counter, "Movement Counter"),  //
              (measurement_sequence_number, "Measurement Sequence Number"))

 public:
  void set_address(uint64_t address) { address_ = address; }

  bool parse_device(const ble_device_base::ESPBTDevice &device) override {
    if (device.address_uint64() != this->address_)
      return false;

    auto res = ruuvi_ble::parse_ruuvi(device);
    if (!res.has_value())
      return false;

    publish_optional(this->humidity_sensor_, res->humidity);
    publish_optional(this->temperature_sensor_, res->temperature);
    publish_optional(this->pressure_sensor_, res->pressure);
    publish_optional(this->acceleration_sensor_, res->acceleration);
    publish_optional(this->acceleration_x_sensor_, res->acceleration_x);
    publish_optional(this->acceleration_y_sensor_, res->acceleration_y);
    publish_optional(this->acceleration_z_sensor_, res->acceleration_z);
    publish_optional(this->battery_voltage_sensor_, res->battery_voltage);
    publish_optional(this->tx_power_sensor_, res->tx_power);
    publish_optional(this->movement_counter_sensor_, res->movement_counter);
    publish_optional(this->measurement_sequence_number_sensor_, res->measurement_sequence_number);
    return true;
  }

  void dump_child_config() override;

 protected:
  uint64_t address_;
};

}  // namespace esphome::ruuvitag
