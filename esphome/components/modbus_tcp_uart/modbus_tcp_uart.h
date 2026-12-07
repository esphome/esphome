#pragma once

#include "mbap.h"
#include "esphome/components/uart/uart_virtual.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cstdint>

namespace esphome::tcp_uart {
class TcpUart;
}  // namespace esphome::tcp_uart

namespace esphome::modbus_tcp_uart {

static constexpr uint32_t DROP_LOG_INTERVAL_MS = 5000;

/// RTU toward the reader, Modbus TCP on a tcp_uart. Client: a response must match the request's transaction id.
/// Server: one request at a time; the reply gets its transaction id.
class ModbusTcpUart : public uart::VirtualUARTComponent<RTU_MAX_SIZE>, public Component {
 public:
  ModbusTcpUart(tcp_uart::TcpUart *parent, bool server) : parent_(parent), server_(server) {}

  void set_reply_timeout(uint32_t ms) { this->reply_timeout_ms_ = ms; }
  // Server: the units that the server devices on the hub answer. The array is in PROGMEM.
  void set_units(const uint8_t *units, uint8_t count) {
    this->units_ = units;
    this->units_count_ = count;
  }

  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void write_array(const uint8_t *data, size_t len) override;
  size_t available_for_write() override;
  uart::UARTFlushResult flush() override;
  bool is_connected() override;

 protected:
  void read_parent_();
  void deliver_mbap_();
  void send_tx_(size_t held);
  void send_rtu_as_mbap_();
  void consume_tx_(size_t len);
  void clear_tx_();
  bool serves_unit_(uint8_t unit) const;
  bool inject_rtu_(uint8_t unit, const uint8_t *pdu, size_t pdu_len);
  // Expected drops (stale or stray frames) and faults (failed reads and sends, a full buffer) have their own rate
  // limit, so frequent expected drops never hide a fault.
  void note_drop_(const LogString *message);
  void note_fault_(const LogString *message);

  static constexpr size_t TCP_FRAME_SIZE = MBAP_HEADER_SIZE + MBAP_MAX_LENGTH - 1;

  tcp_uart::TcpUart *parent_;
  const uint8_t *units_{nullptr};
  RateLimiter<DROP_LOG_INTERVAL_MS> drop_log_;
  RateLimiter<DROP_LOG_INTERVAL_MS> fault_log_;
  // Server: how long the next request waits for the reply.
  uint32_t reply_timeout_ms_{0};
  // Server: when the last request was handed to the hub.
  uint32_t request_ms_{0};
  uint16_t txn_{0};
  uint16_t tcp_len_{0};
  // tx_[0, tx_len_): written, not sent; a whole frame of tx_frame_len_ bytes at the front waits for room.
  uint16_t tx_len_{0};
  uint16_t tx_frame_len_{0};
  // Length of the last frame put into rx_.
  uint16_t rx_last_len_{0};
  uint8_t units_count_{0};
  // The open request's unit and function.
  uint8_t unit_{0};
  uint8_t function_{0};
  bool server_ : 1;
  // Client: a request was sent. Server: a request was delivered.
  bool txn_pending_ : 1 {false};
  // Server: the open request came on a connection that has closed.
  bool orphan_ : 1 {false};
  bool tx_hold_logged_ : 1 {false};
  bool link_was_up_ : 1 {false};
  uint8_t tcp_buf_[TCP_FRAME_SIZE]{};
  uint8_t tx_[RTU_MAX_SIZE]{};
};

}  // namespace esphome::modbus_tcp_uart
