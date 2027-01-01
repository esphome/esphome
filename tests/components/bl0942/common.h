#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "esphome/components/uart/uart_component.h"

namespace esphome::bl0942::testing {

using Bytes = std::vector<uint8_t>;

// A full packet with these register values, as the chip at address 0 sends it: the checksum is the
// sum of the read command and the first 22 bytes, inverted.
inline Bytes packet(uint32_t v_rms, uint32_t cf_cnt = 0, uint8_t status = 0) {
  Bytes bytes(23, 0x00);
  bytes[0] = 0x55;
  for (size_t i = 0; i != 3; i++) {
    bytes[4 + i] = (uint8_t) (v_rms >> (8 * i));
    bytes[13 + i] = (uint8_t) (cf_cnt >> (8 * i));
  }
  bytes[19] = status;
  uint8_t sum = 0x58;
  for (size_t i = 0; i != 22; i++)
    sum += bytes[i];
  bytes[22] = sum ^ 0xFF;
  return bytes;
}

// Records what the driver writes and serves queued bytes to its reads.
class FakeUART : public uart::UARTComponent {
 public:
  std::vector<uint8_t> tx;
  std::vector<uint8_t> rx;

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }
  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty())
      return false;
    *data = this->rx.front();
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }
  size_t available() override { return this->rx.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

}  // namespace esphome::bl0942::testing
