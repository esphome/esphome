#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

#include <vector>

namespace esphome::pvvx_mithermometer {

struct ParseResult {
  optional<float> temperature;
  optional<float> humidity;
  optional<float> battery_level;
  optional<float> battery_voltage;
  int raw_offset;
};

#define PVVX_MITHERMOMETER_SUB_SENSORS(SENSOR) \
  SENSOR(temperature, "Temperature") \
  SENSOR(humidity, "Humidity") \
  SENSOR(battery_level, "Battery Level") \
  SENSOR(battery_voltage, "Battery Voltage")

class PVVXMiThermometer final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS(PVVX_MITHERMOMETER_SUB_SENSORS)
  SUB_SENSOR(signal_strength)

 public:
  void set_address(uint64_t address) { address_ = address; };

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;
  void dump_child_config() override;

 protected:
  uint64_t address_;

  uint8_t last_frame_count_{0};

  optional<ParseResult> parse_header_(const ble_device_base::ServiceData &service_data);
  bool parse_message_(const std::vector<uint8_t> &message, ParseResult &result);
  bool report_results_(const optional<ParseResult> &result, const char *address);
};

}  // namespace esphome::pvvx_mithermometer
