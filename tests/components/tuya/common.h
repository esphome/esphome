#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

#include "esphome/components/tuya/tuya.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/helpers.h"

namespace esphome::tuya::testing {

// UART with an in-memory receive queue and a record of the bytes written
class MockUARTComponent : public uart::UARTComponent {
 public:
  std::vector<uint8_t> rx;
  std::vector<uint8_t> tx;
  // bytes a write takes without blocking
  size_t room{4096};
  // runs inside a write, as a UART debug action does
  std::function<void()> on_write;

  size_t available_for_write() override { return this->room; }

  void write_array(const uint8_t *data, size_t len) override {
    this->tx.insert(this->tx.end(), data, data + len);
    if (this->on_write)
      this->on_write();
  }

  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }

  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty())
      return false;
    *data = this->rx.front();
    return true;
  }

  size_t available() override { return this->rx.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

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
