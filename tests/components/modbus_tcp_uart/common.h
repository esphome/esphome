#pragma once

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>

#include "esphome/components/modbus_tcp_uart/mbap.h"
#include "esphome/components/modbus_tcp_uart/modbus_tcp_uart.h"
#include "esphome/components/tcp_uart/tcp_uart.h"
#include "esphome/core/application.h"

#ifdef USE_HOST

// A fake transport and test access to the link, shared by the modbus_tcp_uart host tests.
namespace esphome::modbus_tcp_uart::testing {

// Unit 1 reads one register from register 0: 01 03 00 00 00 01 84 0A.
inline constexpr uint8_t RTU_READ_REG0[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x0A};

/// Writes unit, PDU and CRC as an RTU frame. dst holds at least pdu_len + 3 bytes. Returns the frame length.
inline size_t write_rtu(uint8_t *dst, uint8_t unit, const uint8_t *pdu, size_t pdu_len) {
  dst[0] = unit;
  std::memcpy(dst + 1, pdu, pdu_len);
  put_le16(dst + pdu_len + 1, crc16(dst, static_cast<uint16_t>(pdu_len + 1)));
  return pdu_len + 3;
}

class Pipe : public tcp_uart::TcpUart {
 public:
  bool is_connected() override { return this->up_; }
  size_t available_for_write() override { return this->room_; }
  void write_array(const uint8_t *data, size_t len) override {
    ASSERT_LE(this->n_ + len, sizeof(this->buf_));
    std::memcpy(this->buf_ + this->n_, data, len);
    this->n_ += len;
  }
  uart::UARTFlushResult flush() override { return this->flushed_; }
  // Bytes from the peer, as if loop() had read them from the socket.
  void feed(const uint8_t *data, size_t len) {
    ASSERT_LE(this->rx_end_ + len, RX_BUFFER_SIZE);
    std::memcpy(this->rx_ + this->rx_end_, data, len);
    this->rx_end_ += static_cast<uint16_t>(len);
  }
  // A session ends or starts, as tcp_uart's link edges run it: a new turn, and an empty buffer for the new session.
  void set_up(bool up) {
    this->up_ = up;
    this->turn_++;
    if (up) {
      this->rx_start_ = this->rx_end_ = 0;
    }
  }
  // Another connection gets the turn while this one stays open.
  void pass_turn() { this->turn_++; }
  bool held() const { return this->held_; }
  // The bytes the link wrote.
  std::span<const uint8_t> sent() const { return {this->buf_, this->n_}; }
  void feed_mbap(uint16_t txn, uint8_t unit, const uint8_t *pdu, size_t pdu_len) {
    uint8_t frame[32];
    ASSERT_LE(MBAP_HEADER_SIZE + pdu_len, sizeof(frame));
    this->feed(frame, write_mbap(frame, txn, unit, pdu, pdu_len));
  }

  bool up_{true};
  size_t room_{1024};
  size_t n_{0};
  uart::UARTFlushResult flushed_{uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS};
  uint8_t buf_[300]{};
};

// Test access to the link's state.
class TestLink : public ModbusTcpUart {
 public:
  TestLink(Pipe *pipe, bool server) : ModbusTcpUart(pipe, server) {}

  // Hands one MBAP frame to the link, as if it had been read from the transport.
  void push(uint16_t txn, uint8_t unit, const uint8_t *pdu, size_t pdu_len) {
    static_cast<Pipe *>(this->parent_)->feed_mbap(txn, unit, pdu, pdu_len);
    this->read_parent_();
  }

  uint16_t txn() const { return this->txn_; }
  bool pending() const { return this->txn_pending_; }
  uint16_t held() const { return this->tx_len_; }
};

class ClientLink : public TestLink {
 public:
  explicit ClientLink(Pipe *pipe) : TestLink(pipe, false) {}

  // A request for function was sent with transaction txn.
  void arm(uint16_t txn, uint8_t function = 0x03) {
    this->txn_ = txn;
    this->function_ = function;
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

// The wait after a broadcast that code generation sets on a server link without a bridged serial line.
static constexpr uint32_t BROADCAST_TURNAROUND_MS = 200;

class ServerLink : public TestLink {
 public:
  explicit ServerLink(Pipe *pipe) : TestLink(pipe, true) {
    this->set_reply_timeout(1000);
    this->set_broadcast_wait(BROADCAST_TURNAROUND_MS);
  }

  void hold_reply(uint8_t n) { this->tx_len_ = n; }
  // ms pass since the last request was handed to the hub or answered.
  void age(uint32_t ms) { this->request_ms_ -= ms; }
  void expire() { this->age(this->reply_timeout_ms_); }
  // The hub reads the whole request waiting in the link.
  bool hub_reads() {
    uint8_t taken[16];
    const size_t n = this->available();
    return n != 0 && n <= sizeof(taken) && this->read_array(taken, n);
  }

  // Writes an RTU frame with its CRC, the way the hub answers.
  void answer(std::initializer_list<uint8_t> body) {
    uint8_t frame[16];
    ASSERT_LE(body.size() + 2, sizeof(frame));
    this->write_array(frame, write_rtu(frame, *body.begin(), body.begin() + 1, body.size() - 1));
  }

  void deliver() { this->read_parent_(); }
  bool drop_logged() const { return !this->drop_log_.ready(App.get_loop_component_start_time()); }
  bool fault_logged() const { return !this->fault_log_.ready(App.get_loop_component_start_time()); }
};

}  // namespace esphome::modbus_tcp_uart::testing

#endif  // USE_HOST
