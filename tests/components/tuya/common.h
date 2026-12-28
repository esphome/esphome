#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include "esphome/components/tuya/tuya.h"
#include "esphome/core/helpers.h"

namespace esphome::tuya::testing {

// A Tuya controller without a transport: records the integer values it sends, per datapoint, and
// lets a test play the MCU by reporting datapoints back.
class FakeTuya : public Tuya {
 public:
  void report(uint8_t id, TuyaDatapointType type, uint32_t value) {
    TuyaDatapoint datapoint{};
    datapoint.id = id;
    datapoint.type = type;
    datapoint.len = type == TuyaDatapointType::BOOLEAN ? 1 : 4;
    datapoint.value_uint = value;
    this->handle_datapoint_(datapoint);
  }
  void report_integer(uint8_t id, uint32_t value) { this->report(id, TuyaDatapointType::INTEGER, value); }

  std::map<uint8_t, std::vector<uint32_t>> integer_writes;

 protected:
  void send_datapoint_command(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data,
                              size_t len) override {
    if (datapoint_type == TuyaDatapointType::INTEGER && len == 4)
      this->integer_writes[datapoint_id].push_back(encode_uint32(data[0], data[1], data[2], data[3]));
  }
};

}  // namespace esphome::tuya::testing
