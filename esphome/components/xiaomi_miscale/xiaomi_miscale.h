#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/ble_device_base/ble_device.h"

#include <vector>

namespace esphome::xiaomi_miscale {

struct ParseResult {
  int version;
  optional<float> weight;
  optional<float> impedance;
};

#define XIAOMI_MISCALE_SUB_SENSORS(SENSOR) \
  SENSOR(weight, "Weight") \
  SENSOR(impedance, "Impedance")

class XiaomiMiscale final : public ble_device_base::ESPBTDeviceListener {
  SUB_SENSORS(XIAOMI_MISCALE_SUB_SENSORS)

 public:
  void set_address(uint64_t address) { address_ = address; };

  bool parse_device(const ble_device_base::ESPBTDevice &device) override;
  void dump_child_config() override;
  void set_clear_impedance(bool clear_impedance) { clear_impedance_ = clear_impedance; }

 protected:
  uint64_t address_;
  bool clear_impedance_{false};

  optional<ParseResult> parse_header_(const ble_device_base::ServiceData &service_data);
  bool parse_message_(const std::vector<uint8_t> &message, ParseResult &result);
  bool parse_message_v1_(const std::vector<uint8_t> &message, ParseResult &result);
  bool parse_message_v2_(const std::vector<uint8_t> &message, ParseResult &result);
  bool report_results_(const optional<ParseResult> &result, const char *address);
};

}  // namespace esphome::xiaomi_miscale
