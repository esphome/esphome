#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "esphome/components/modbus_tcp_uart/mbap.h"
#include "esphome/components/modbus_tcp_uart/modbus_tcp_uart.h"
#include "esphome/components/tcp_uart/tcp_uart.h"
#include "esphome/core/application.h"

#ifdef USE_HOST

// A fake transport and test access to the link, shared by the modbus_tcp_uart host tests.
namespace esphome::modbus_tcp_uart::testing {

class Pipe : public tcp_uart::TcpUart {
 public:
  bool is_connected() override { return this->up_; }
  size_t available() override { return this->rx_n_; }
  size_t available_for_write() override { return this->room_; }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->fail_reads_ || len > this->rx_n_) {
      return false;
    }
    std::memcpy(data, this->rx_, len);
    this->rx_n_ -= len;
    std::memmove(this->rx_, this->rx_ + len, this->rx_n_);
    return true;
  }
  void write_array(const uint8_t *data, size_t len) override {
    ASSERT_LE(this->n_ + len, sizeof(this->buf_));
    std::memcpy(this->buf_ + this->n_, data, len);
    this->n_ += len;
  }
  uart::UARTFlushResult flush() override { return this->flushed_; }
  void feed(const uint8_t *data, size_t len) {
    ASSERT_LE(this->rx_n_ + len, sizeof(this->rx_));
    std::memcpy(this->rx_ + this->rx_n_, data, len);
    this->rx_n_ += len;
  }
  void feed_mbap(uint16_t txn, uint8_t unit, const uint8_t *pdu, size_t pdu_len) {
    uint8_t frame[32];
    ASSERT_LE(MBAP_HEADER_SIZE + pdu_len, sizeof(frame));
    this->feed(frame, write_mbap(frame, txn, unit, pdu, pdu_len));
  }

  bool up_{true};
  bool fail_reads_{false};
  size_t room_{1024};
  size_t n_{0};
  uart::UARTFlushResult flushed_{uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS};
  uint8_t buf_[300]{};
  size_t rx_n_{0};
  uint8_t rx_[64]{};
};

// Test access to the link's state.
class TestLink : public ModbusTcpUart {
 public:
  TestLink(Pipe *pipe, bool server) : ModbusTcpUart(pipe, server) {}

  // Hands one MBAP frame to the link, as if it had been read from the transport.
  void push(uint16_t txn, uint8_t unit, const uint8_t *pdu, size_t pdu_len) {
    ASSERT_LE(this->tcp_len_ + MBAP_HEADER_SIZE + pdu_len, sizeof(this->tcp_buf_));
    this->tcp_len_ += static_cast<uint16_t>(write_mbap(this->tcp_buf_ + this->tcp_len_, txn, unit, pdu, pdu_len));
    this->deliver_mbap_();
  }

  uint16_t txn() const { return this->txn_; }
  bool pending() const { return this->txn_pending_; }
  uint16_t held() const { return this->tx_len_; }
};

class ClientLink : public TestLink {
 public:
  explicit ClientLink(Pipe *pipe) : TestLink(pipe, false) {}

  void arm(uint16_t txn) {
    this->txn_ = txn;
    this->txn_pending_ = true;
  }

  void set_txn(uint16_t txn) { this->txn_ = txn; }

  // A whole frame that waits for room in the transport.
  void preload(const uint8_t *frame, size_t n) {
    std::memcpy(this->tx_, frame, n);
    this->tx_len_ = static_cast<uint16_t>(n);
    this->tx_frame_len_ = static_cast<uint16_t>(n);
  }

  const uint8_t *held_bytes() const { return this->tx_; }
};

class ServerLink : public TestLink {
 public:
  explicit ServerLink(Pipe *pipe) : TestLink(pipe, true) { this->set_reply_timeout(1000); }

  void hold_reply(uint8_t n) { this->tx_len_ = n; }
  void expire() { this->request_ms_ -= this->reply_timeout_ms_; }
  // Moves the start of the quiet period back, as if the stream had been quiet that long.
  void quiet_for(uint32_t ms) { this->resync_from_ms_ -= ms; }

  // Writes an RTU frame with its CRC, the way the hub answers.
  void answer(std::initializer_list<uint8_t> body) {
    uint8_t frame[16];
    ASSERT_LE(body.size() + 2, sizeof(frame));
    std::copy(body.begin(), body.end(), frame);
    put_le16(frame + body.size(), crc16(frame, body.size()));
    this->write_array(frame, body.size() + 2);
  }

  void deliver() { this->deliver_mbap_(); }
  bool drop_logged() const { return !this->drop_log_.ready(App.get_loop_component_start_time()); }
  void clear_drop_log() { this->drop_log_.reset(); }
};

}  // namespace esphome::modbus_tcp_uart::testing

#endif  // USE_HOST
