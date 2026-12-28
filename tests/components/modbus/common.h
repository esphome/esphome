#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/helpers.h"

namespace esphome::modbus::testing {

// Copies a PDU so a test can compare it after the span is gone.
inline std::vector<uint8_t> vec(std::span<const uint8_t> pdu) { return {pdu.begin(), pdu.end()}; }

// A complete wire frame: address + PDU + CRC16 (low byte first).
inline std::vector<uint8_t> rtu_frame(uint8_t address, std::span<const uint8_t> pdu) {
  std::vector<uint8_t> frame{address};
  frame.insert(frame.end(), pdu.begin(), pdu.end());
  const uint16_t crc = crc16(frame.data(), frame.size());
  frame.push_back(crc & 0xFF);
  frame.push_back(crc >> 8);
  return frame;
}

// A UART that discards all writes, for tests that never inspect the wire.
class NullUART : public uart::UARTComponent {
 public:
  // 8N1, matching what the uart schema emits for a real hub; the framing drives the modbus
  // interframe timing, so leaving data/stop bits at their zero defaults would not be representative.
  NullUART() {
    this->set_baud_rate(115200);
    this->set_data_bits(8);
    this->set_stop_bits(1);
    this->set_parity(uart::UART_CONFIG_PARITY_NONE);
  }
  void write_array(const uint8_t *data, size_t len) override {}
  bool peek_byte(uint8_t *data) override { return false; }
  bool read_array(uint8_t *data, size_t len) override { return false; }
  size_t available() override { return 0; }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS; }
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
  void check_logger_conflict() override {}
};

// A UART that records every byte written so tests can assert on the exact wire response.
class RecordingUART : public NullUART {
 public:
  void write_array(const uint8_t *data, size_t len) override {
    this->written.insert(this->written.end(), data, data + len);
  }

  std::vector<uint8_t> written;
};

// A UART the test can inject received bytes into, so frames travel the full receive path
// (receive_modbus_frames -> parse -> dispatch) through hub.loop(). Writes are recorded.
class InjectableUART : public RecordingUART {
 public:
  bool peek_byte(uint8_t *data) override {
    if (this->rx_.empty())
      return false;
    *data = this->rx_.front();
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (len > this->rx_.size())
      return false;
    memcpy(data, this->rx_.data(), len);
    this->rx_.erase(this->rx_.begin(), this->rx_.begin() + len);
    return true;
  }
  size_t available() override { return this->rx_.size(); }

  // Queues a complete wire frame.
  void inject_frame(uint8_t address, std::span<const uint8_t> pdu) { this->inject_bytes(rtu_frame(address, pdu)); }

  // Queues raw bytes as they arrive on the wire, such as a stray byte behind a frame.
  void inject_bytes(std::span<const uint8_t> bytes) { this->rx_.insert(this->rx_.end(), bytes.begin(), bytes.end()); }

 private:
  std::vector<uint8_t> rx_;
};

}  // namespace esphome::modbus::testing
