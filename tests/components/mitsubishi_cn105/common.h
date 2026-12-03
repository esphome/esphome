#pragma once

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <vector>
#include "esphome/components/uart/uart_component.h"
#include "esphome/components/mitsubishi_cn105/mitsubishi_cn105.h"
#include "esphome/components/mitsubishi_cn105/mitsubishi_cn105_component.h"
#include "esphome/components/mitsubishi_cn105/mitsubishi_cn105_climate.h"

namespace esphome::mitsubishi_cn105::testing {

class MockUARTComponent : public uart::UARTComponent {
 public:
  std::vector<uint8_t> tx;
  std::vector<uint8_t> rx;

  void push_rx(std::initializer_list<uint8_t> data) { this->rx.insert(this->rx.end(), data.begin(), data.end()); }

  // UARTComponent
  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }

  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len) {
      return false;
    }

    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }

  size_t available() override { return this->rx.size(); }

  MOCK_METHOD(bool, peek_byte, (uint8_t *data), (override));
  MOCK_METHOD(uart::UARTFlushResult, flush, (), (override));
  MOCK_METHOD(void, check_logger_conflict, (), (override));
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif  // defined(USE_ESP8266) || defined(USE_ESP32)
};

// Appends a frame and its checksum to the RX buffer.
template<std::size_t N> inline void push_frame(MockUARTComponent &uart, const std::array<uint8_t, N> &frame) {
  uart.rx.insert(uart.rx.end(), frame.begin(), frame.end());
  uint8_t sum = 0;
  for (const uint8_t value : frame) {
    sum += value;
  }
  uart.rx.push_back(static_cast<uint8_t>(0xFC - sum));
}

// Installer pages captured from an SVZ-AP24NL-U1. These are fixtures, never write baselines.
inline constexpr std::array<std::array<uint8_t, 16>, 2> INSTALLER_PAGES{{
    {0x20, 0x06, 0x0B, 0x0D, 0x11, 0x14, 0x18, 0x3E, 0x41, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x58, 0},
    {0x22, 0x1F, 0x22, 0x24, 0x2A, 0x2D, 0x31, 0x36, 0x38, 0x5D, 0x62, 0x66, 0x69, 0x6E, 0x72, 0},
}};

inline void push_installer_page(MockUARTComponent &uart, const std::array<uint8_t, 16> &page) {
  std::array<uint8_t, 21> frame{0xFC, 0x62, 1, 0x30, 0x10};
  std::copy(page.begin(), page.end(), frame.begin() + 5);
  push_frame(uart, frame);
}

// Raw 0x02 mode bytes.
static constexpr uint8_t RAW_MODE_HEAT = 0x01;
static constexpr uint8_t RAW_MODE_COOL = 0x03;
static constexpr uint8_t RAW_MODE_AUTO = 0x08;

// 0x02 settings: target 24°C (encoding A), fan auto, vane position 4, wide vane swing.
inline void push_settings_response(MockUARTComponent &uart, bool power_on = false, uint8_t raw_mode = RAW_MODE_AUTO) {
  push_frame(uart, std::array<uint8_t, 21>{0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00, power_on, raw_mode, 0x07,
                                           0x00, 0x04, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00,     0x00});
}

// 0x03 room temperature, 21°C by default, in whole degrees.
inline void push_room_temperature_response(MockUARTComponent &uart, uint8_t celsius = 21) {
  std::array<uint8_t, 21> frame{0xFC, 0x62, 0x01, 0x30, 0x10, 0x03};
  frame[8] = celsius - 10;
  frame[11] = celsius * 2 + 128;
  push_frame(uart, frame);
}

// 0x06 operating status.
inline void push_operating_status_response(MockUARTComponent &uart, bool operating) {
  push_frame(uart, std::array<uint8_t, 21>{0xFC, 0x62, 0x01, 0x30, 0x10, 0x06, 0x00, 0x00, 0x00, operating, 0x00,
                                           0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
}

// Write settings acknowledgement.
inline void push_write_settings_response(MockUARTComponent &uart) {
  push_frame(uart, std::array<uint8_t, 21>{0xFC, 0x61, 0x01, 0x30, 0x10});
}

class TestableMitsubishiCN105 : public MitsubishiCN105 {
 public:
  using MitsubishiCN105::MitsubishiCN105;
  using MitsubishiCN105::State;
  using MitsubishiCN105::PropertyId;
  using MitsubishiCN105::state_;
  using MitsubishiCN105::status_;
  using MitsubishiCN105::operation_start_ms_;
  using MitsubishiCN105::property_context_;
  using MitsubishiCN105::status_update_wait_credit_ms_;
  using MitsubishiCN105::pending_updates_;
  using MitsubishiCN105::is_operating_status_unsupported_;

  void set_state(State s) { this->set_state_(s); }
  void apply_settings() { this->apply_settings_(); }

  static inline uint32_t test_loop_time_ms = 0;

  void set_current_time(uint32_t ms) { test_loop_time_ms = ms; }
};

}  // namespace esphome::mitsubishi_cn105::testing
