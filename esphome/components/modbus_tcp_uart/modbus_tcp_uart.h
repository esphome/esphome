#pragma once

#include "mbap.h"
#include "esphome/components/uart/uart_virtual.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include <cstdint>

namespace esphome::tcp_uart {
class TcpUart;
}  // namespace esphome::tcp_uart

namespace esphome::modbus_tcp_uart {

static constexpr uint32_t DROP_LOG_INTERVAL_MS = 5000;
// Server: how long a request waits after a broadcast, the top of the serial line turnaround delay (100 to 200 ms).
// Without a bridged serial line; code generation adds the bridge's frame gap and the time a broadcast takes on it.
static constexpr uint32_t BROADCAST_TURNAROUND_MS = 200;
// Server: how long a request for a gateway exception waits for room for it, as long as tcp_uart waits for a stalled
// send.
static constexpr uint32_t EXCEPTION_ROOM_WAIT_MS = 5000;

/// RTU toward the reader, Modbus TCP on a tcp_uart. Client: a response must match the request's transaction id.
/// Server: one request at a time; the reply gets its transaction id.
class ModbusTcpUart : public uart::VirtualUARTComponent<modbus_base::MAX_FRAME_SIZE>, public Component {
 public:
  ModbusTcpUart(tcp_uart::TcpUart *parent, bool server) : parent_(parent), server_(server) {}

  void set_reply_timeout(uint32_t ms) { this->reply_timeout_ms_ = ms; }
  // Server: how long a request waits after a broadcast, with a serial line bridged to this link.
  void set_broadcast_wait(uint32_t ms) { this->broadcast_wait_ms_ = ms; }
  // Server: the units that the server devices on the hub answer. The array is in PROGMEM.
  void set_units(const uint8_t *units, uint8_t count) {
    this->units_ = units;
    this->units_count_ = count;
  }

  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  bool read_array(uint8_t *data, size_t len) override;
  void write_array(const uint8_t *data, size_t len) override;
  size_t available_for_write() override;
  uart::UARTFlushResult flush() override;
  bool is_connected() override;

 protected:
  void read_parent_();
  void send_tx_(size_t held);
  void send_rtu_as_mbap_();
  void consume_tx_(size_t len);
  void clear_tx_();
  void release_turn_();
  // Server: the open request gets no reply.
  void end_server_request_() {
    if (this->server_) {
      this->txn_pending_ = false;
    }
  }
  // Server: the frame at the front of tx_ is from the open request's unit and function, an exception included.
  bool answers_request_() const {
    return this->txn_pending_ && this->tx_[0] == this->unit_ &&
           (this->tx_[1] & modbus_base::FUNCTION_CODE_MASK) == this->function_;
  }
  bool serves_unit_(uint8_t unit) const;
  // Answers the request with an exception PDU, for a request no device on the hub can answer.
  bool reply_exception_(const Mbap &request, modbus_base::ExceptionCode code);
  bool inject_rtu_(uint8_t unit, const uint8_t *pdu, size_t pdu_len);

  tcp_uart::TcpUart *parent_;
  const uint8_t *units_{nullptr};
  // Expected drops (stale or stray frames) and faults (failed sends, a full buffer, a bad length) have their own rate
  // limit, so frequent expected drops never hide a fault.
  RateLimiter<DROP_LOG_INTERVAL_MS> drop_log_;
  RateLimiter<DROP_LOG_INTERVAL_MS> fault_log_;
  // Server: how long the next request waits for the reply.
  uint32_t reply_timeout_ms_{0};
  uint32_t broadcast_wait_ms_{BROADCAST_TURNAROUND_MS};
  // Server: when the last request was handed to the hub or answered with a gateway exception, or when the hub read
  // the last broadcast.
  uint32_t request_ms_{0};
  uint16_t txn_{0};
  // tx_[0, tx_len_): written, not sent; a whole frame of tx_frame_len_ bytes at the front waits for room.
  uint16_t tx_len_{0};
  uint16_t tx_frame_len_{0};
  // Length of the last frame put into rx_, and the tcp_uart turn it came on. Server: the open request's turn.
  uint16_t rx_last_len_{0};
  uint16_t turn_{0};
  uint8_t units_count_{0};
  // The open request's unit and function.
  uint8_t unit_{0};
  uint8_t function_{0};
  bool server_ : 1;
  // Client: a request was sent. Server: a request was delivered.
  bool txn_pending_ : 1 {false};
  // Server: the last request was a broadcast.
  bool broadcast_ : 1 {false};
  uint8_t tx_[modbus_base::MAX_FRAME_SIZE]{};
};

}  // namespace esphome::modbus_tcp_uart
