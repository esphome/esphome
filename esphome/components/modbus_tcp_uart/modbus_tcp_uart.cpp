#include "modbus_tcp_uart.h"

#include "esphome/components/tcp_uart/tcp_uart.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstring>
#include <span>

namespace esphome::modbus_tcp_uart {

ESPHOME_LOG_TAG(TAG, "modbus_tcp_uart");

// MBAP header, then the function code with its top bit set and the exception code.
static constexpr size_t EXCEPTION_FRAME_SIZE = MBAP_HEADER_SIZE + 2;

static void note(RateLimiter<DROP_LOG_INTERVAL_MS> &limit, const LogString *message) {
  if (limit.allow(App.get_loop_component_start_time())) {
    ESP_LOGW(TAG, "%s", LOG_STR_ARG(message));
  }
}

void ModbusTcpUart::dump_config() {
  if (this->server_) {
    ESP_LOGCONFIG(TAG,
                  "Modbus TCP UART:\n"
                  "  Role: server\n"
                  "  Reply timeout: %" PRIu32 " ms",
                  this->reply_timeout_ms_);
  } else {
    ESP_LOGCONFIG(TAG, "Modbus TCP UART:\n"
                       "  Role: client");
  }
}

bool ModbusTcpUart::is_connected() { return this->parent_->is_connected(); }

// The units are in flash on ESP8266.
bool ModbusTcpUart::serves_unit_(uint8_t unit) const {
  for (uint8_t i = 0; i != this->units_count_; i++) {
    if (progmem_read_byte(this->units_ + i) == unit) {
      return true;
    }
  }
  return false;
}

void ModbusTcpUart::clear_tx_() {
  this->tx_len_ = 0;
  this->tx_frame_len_ = 0;
}

void ModbusTcpUart::consume_tx_(size_t len) {
  this->tx_len_ = static_cast<uint16_t>(this->tx_len_ - len);
  std::memmove(this->tx_, this->tx_ + len, this->tx_len_);
  this->tx_frame_len_ = 0;
}

void ModbusTcpUart::loop() {
  // The last frame put into rx_ came on a turn that is over. The reader keeps it only once it has started it, so it
  // never holds a part of a frame that the next one would join.
  if (this->turn_ != this->parent_->turn() && this->rx_last_len_ != 0 && this->available() == this->rx_last_len_) {
    note(this->drop_log_, LOG_STR("Connection changed, dropped an unread Modbus frame"));
    this->rx_.clear();
    this->end_server_request_();
  }
  if (this->tx_frame_len_ != 0) {
    this->send_tx_(0);
  }
  // Bytes of a closed session stay in tcp_uart until the next one starts. They are no requests to answer.
  if (!this->parent_->unread().empty() && this->is_connected()) {
    this->read_parent_();
  }
  // Server: a turn that waits for no reply and no unread broadcast, or for an overdue one, goes to the next client.
  // Released again each pass, so the rest names what a request started in the unread bytes still lacks as they come in.
  // A broadcast the reader has not taken would be dropped once the turn changes.
  const bool waits = this->txn_pending_ || (this->broadcast_ && this->available() != 0);
  const uint32_t now = App.get_loop_component_start_time();
  if (this->server_ && (!waits || now - this->request_ms_ >= this->reply_timeout_ms_)) {
    this->release_turn_();
  }
  this->last_loop_ms_ = now;
}

// Releases the current turn, also one whose first request is not in yet. Its unread requests still reach the reader.
void ModbusTcpUart::release_turn_() {
  const std::span<const uint8_t> unread = this->parent_->unread();
  this->parent_->release_turn(static_cast<uint16_t>(mbap_missing(unread.data(), unread.size())));
}

bool ModbusTcpUart::read_array(uint8_t *data, size_t len) {
  if (!VirtualUARTComponent::read_array(data, len)) {
    return false;
  }
  // A bridge sends the broadcast on only once it has read it, so the turnaround delay starts here.
  if (this->broadcast_ && len != 0 && this->available() == 0) {
    this->request_ms_ = App.get_loop_component_start_time();
    this->last_loop_ms_ = this->request_ms_;
  }
  return true;
}

void ModbusTcpUart::write_array(const uint8_t *data, size_t len) {
  // Nothing to add, and a held frame stays.
  if (len == 0) {
    return;
  }
  this->debug_bytes_(uart::UART_DIRECTION_TX, data, len);
  // Client: a write starts or continues a new request, so the previous one is over, also while this one is incomplete
  // or waits for room. A late reply to it is dropped.
  if (!this->server_) {
    this->txn_pending_ = false;
  }
  // The new request is still buffered, so this write answers the previous one.
  if (this->server_ && this->available() != 0) {
    note(this->drop_log_, LOG_STR("Reply to the previous request, dropped"));
    return;
  }
  // A held frame is replaced by the next write.
  if (this->tx_frame_len_ != 0) {
    note(this->drop_log_, LOG_STR("Dropping a held Modbus frame"));
    this->consume_tx_(this->tx_frame_len_);
  }
  if (this->tx_len_ != 0 && this->tx_len_ + len > sizeof(this->tx_)) {
    note(this->drop_log_, LOG_STR("Part of a Modbus frame dropped"));
    this->tx_len_ = 0;
  }
  if (len > sizeof(this->tx_)) {
    note(this->drop_log_, LOG_STR("Not a Modbus frame, dropped"));
    return;
  }
  const size_t held = this->tx_len_;
  std::memcpy(this->tx_ + held, data, len);
  this->tx_len_ = static_cast<uint16_t>(held + len);
  this->send_tx_(held);
}

void ModbusTcpUart::send_tx_(size_t held) {
  while (this->tx_len_ != 0) {
    if (this->tx_frame_len_ == 0) {
      uint16_t frame_len = 0;
      const Take take = take_rtu(this->tx_, this->tx_len_, this->server_, &frame_len);
      // The held part goes on in this write when the two together are a frame, even if this write holds a frame by
      // itself. Else it is dropped when the write cannot continue it, or is a frame alone.
      if (held != 0 && take != Take::TAKE_FRAME) {
        if (take == Take::TAKE_NEED_MORE &&
            take_rtu(this->tx_ + held, this->tx_len_ - held, this->server_, &frame_len) != Take::TAKE_FRAME) {
          return;
        }
        note(this->drop_log_, LOG_STR("Part of a Modbus frame dropped"));
        this->consume_tx_(held);
        held = 0;
        continue;
      }
      if (take == Take::TAKE_NEED_MORE) {
        return;
      }
      if (take == Take::TAKE_BAD) {
        note(this->drop_log_, LOG_STR("Not a Modbus frame, dropped"));
        this->tx_len_ = 0;
        // Server: the hub has answered, so the next client need not wait out the reply timeout. A frame from another
        // unit or for another function is no answer to it.
        if (this->server_ && this->answers_request_()) {
          this->txn_pending_ = false;
          this->release_turn_();
        }
        return;
      }
      this->tx_frame_len_ = frame_len;
      held = held > frame_len ? held - frame_len : 0;
    }
    this->send_rtu_as_mbap_();
    if (this->tx_frame_len_ != 0) {
      return;
    }
  }
}

size_t ModbusTcpUart::available_for_write() {
  if (!this->is_connected() || this->tx_frame_len_ != 0) {
    return 0;
  }
  return sizeof(this->tx_) - this->tx_len_;
}

uart::UARTFlushResult ModbusTcpUart::flush() {
  if (this->tx_frame_len_ != 0) {
    this->send_tx_(0);
  }
  // Written bytes that are not sent yet, a part of a frame or a frame that waits for room, are still queued.
  // A down link reports FAILED, as tcp_uart does.
  if (this->tx_len_ != 0) {
    return this->is_connected() ? uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT
                                : uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  }
  return this->parent_->flush();
}

void ModbusTcpUart::read_parent_() {
  // Frames are parsed in tcp_uart's buffer; frame.pdu stays valid until consume().
  const std::span<const uint8_t> unread = this->parent_->unread();
  size_t pos = 0;
  while (pos < unread.size()) {
    Mbap frame;
    size_t used = 0;
    const size_t left = unread.size() - pos;
    switch (take_mbap(unread.data() + pos, left, &frame, &used)) {
      case Take::TAKE_NEED_MORE:
        used = 0;
        break;
      case Take::TAKE_BAD: {
        // [TCP 4.4.2.2] discards only the bad frame. A usable length says where it ends.
        if (used == 0) {
          // No frame boundary left in the stream, so the connection is closed; the client opens a new one.
          note(this->fault_log_, LOG_STR("Invalid MBAP length, closing the connection"));
          this->parent_->consume(unread.size());
          this->parent_->close_turn();
          return;
        }
        if (used > left) {
          used = 0;
        } else {
          note(this->drop_log_, LOG_STR("Invalid MBAP protocol id, frame skipped"));
        }
        break;
      }
      case Take::TAKE_FRAME: {
        if (!mbap_pdu_length_matches(frame, !this->server_)) {
          note(this->drop_log_, LOG_STR("PDU length does not match its function code, frame skipped"));
          break;
        }
        if (this->server_) {
          // One request at a time, until the last one is answered or overdue. A request the reader has started
          // stays until its tail is read, so the next one never joins its first bytes.
          uint32_t now = App.get_loop_component_start_time();
          const size_t unread_rx = this->available();
          const bool started = unread_rx != 0 && unread_rx < this->rx_last_len_;
          bool busy = unread_rx != 0 || this->txn_pending_;
          if (busy && (started || now - this->request_ms_ < this->reply_timeout_ms_)) {
            used = 0;
            break;
          }
          if (busy) {
            note(this->drop_log_, LOG_STR("Unanswered request replaced"));
            this->rx_.clear();
            this->clear_tx_();
            this->txn_pending_ = false;
          }
          // Nothing answers a broadcast, so the next request waits out a turnaround delay. A bridge reads this link
          // without frame gaps and would send both requests as one frame. After a loop stall it may still hold the
          // broadcast, so the wait must also have ended by the previous pass, on which the bridge sent it.
          if (this->broadcast_ && (now - this->request_ms_ < this->broadcast_wait_ms_ ||
                                   this->last_loop_ms_ - this->request_ms_ < this->broadcast_wait_ms_)) {
            used = 0;
            break;
          }
          // The hub would wait for another device's reply, and none is on this link. A gateway answers at once, so
          // the client need not wait out its timeout.
          if (frame.unit != modbus_base::BROADCAST_ADDRESS && this->units_ != nullptr &&
              !this->serves_unit_(frame.unit)) {
            auto log_unanswered = [this, now, unit = frame.unit]() {
              if (this->fault_log_.allow(now)) {
                ESP_LOGW(TAG, "No server for unit %u, could not answer, request dropped", unit);
              }
            };
            // The request waits in tcp_uart until its answer fits, for a client that reads its replies. One that
            // reads none would keep the turn, so the request is dropped after as long as tcp_uart waits for a
            // stalled send.
            if (this->parent_->available_for_write() < EXCEPTION_FRAME_SIZE) {
              if (now - this->request_ms_ < tcp_uart::TX_STALL_TIMEOUT_MS) {
                used = 0;
              } else {
                log_unanswered();
              }
              break;
            }
            if (!this->reply_exception_(frame, modbus_base::ExceptionCode::GATEWAY_TARGET_DEVICE_FAILED_TO_RESPOND)) {
              log_unanswered();
              // A send fails when its connection closed. The requests behind this one came on it too, so none is run.
              this->parent_->consume(unread.size());
              return;
            }
            // The wait for room for the next answer starts here. The broadcast turnaround is already over.
            this->request_ms_ = now;
            this->broadcast_ = false;
            if (this->drop_log_.allow(now)) {
              ESP_LOGW(TAG, "No server for unit %u, answered with a gateway exception", frame.unit);
            }
            break;
          }
          this->request_ms_ = now;
          this->last_loop_ms_ = now;
          this->broadcast_ = frame.unit == modbus_base::BROADCAST_ADDRESS;
          // Address 0 is a broadcast. Nothing answers it.
          if (frame.unit != modbus_base::BROADCAST_ADDRESS) {
            this->txn_ = frame.txn;
            this->unit_ = frame.unit;
            this->function_ = frame.pdu[0];
            this->txn_pending_ = true;
          }
          if (!this->inject_rtu_(frame.unit, frame.pdu, frame.pdu_len)) {
            this->txn_pending_ = false;
            note(this->fault_log_, LOG_STR("RX buffer full, dropped the request"));
          } else if (this->txn_pending_ || this->broadcast_) {
            // The reply goes to this connection, so the turn stays with it. A broadcast keeps it until it is read.
            this->parent_->hold_turn();
          }
          break;
        }
        if (!this->txn_pending_ || frame.txn != this->txn_) {
          if (this->drop_log_.allow(App.get_loop_component_start_time())) {
            ESP_LOGW(TAG, "Dropped transaction %u, expected %u", frame.txn, this->txn_);
          }
          break;
        }
        // An exception reply sets the top bit of the request's function code.
        if ((frame.pdu[0] & modbus_base::FUNCTION_CODE_MASK) != this->function_) {
          note(this->drop_log_, LOG_STR("Response for another function, dropped"));
          break;
        }
        // [TCP 4.4.1.3] The client discards the response's unit. The hub expects the address it asked.
        this->txn_pending_ = false;
        if (!this->inject_rtu_(this->unit_, frame.pdu, frame.pdu_len)) {
          note(this->fault_log_, LOG_STR("RX buffer full, dropped the response"));
        }
        break;
      }
    }
    if (used == 0) {
      break;
    }
    pos += used;
  }
  // A frame the reader cannot take yet stays in tcp_uart.
  this->parent_->consume(pos);
}

// Puts unit, PDU and CRC into rx_ as one RTU frame, or nothing when it does not fit.
bool ModbusTcpUart::inject_rtu_(uint8_t unit, const uint8_t *pdu, size_t pdu_len) {
  const size_t rtu_len = pdu_len + 3;
  if (rtu_len > this->rx_.free_space()) {
    return false;
  }
  uint8_t crc[2];
  put_le16(crc, crc16(pdu, static_cast<uint16_t>(pdu_len), crc16(&unit, 1)));
  this->rx_.push(unit);
  this->rx_.push(pdu, pdu_len);
  this->rx_.push(crc, sizeof(crc));
  this->rx_last_len_ = static_cast<uint16_t>(rtu_len);
  this->turn_ = this->parent_->turn();
  return true;
}

// Sends an exception reply for request, which the transport has room for. False when the send failed.
bool ModbusTcpUart::reply_exception_(const Mbap &request, modbus_base::ExceptionCode code) {
  const uint8_t pdu[] = {static_cast<uint8_t>(request.pdu[0] | modbus_base::FUNCTION_CODE_EXCEPTION_MASK),
                         static_cast<uint8_t>(code)};
  uint8_t frame[EXCEPTION_FRAME_SIZE];
  static_assert(sizeof(frame) == MBAP_HEADER_SIZE + sizeof(pdu));
  this->parent_->write_array(frame, write_mbap(frame, request.txn, request.unit, pdu, sizeof(pdu)));
  return this->parent_->flush() != uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
}

void ModbusTcpUart::send_rtu_as_mbap_() {
  if (!this->is_connected()) {
    note(this->drop_log_, LOG_STR("Not connected, dropped the Modbus frame"));
    this->clear_tx_();
    this->end_server_request_();
    return;
  }
  uint16_t txn;
  if (this->server_) {
    // A late reply to an earlier request, or one from another unit, must not take this request's id.
    if (!this->answers_request_()) {
      note(this->drop_log_, LOG_STR("Reply without a matching request, dropped"));
      this->consume_tx_(this->tx_frame_len_);
      return;
    }
    if (this->turn_ != this->parent_->turn()) {
      note(this->drop_log_, LOG_STR("Reply to a request from a connection that lost its turn, dropped"));
      this->consume_tx_(this->tx_frame_len_);
      this->txn_pending_ = false;
      return;
    }
    txn = this->txn_;
  } else {
    txn = this->txn_ == 0xFFFF ? 1 : static_cast<uint16_t>(this->txn_ + 1);
  }
  // The frame comes from take_rtu(): 4 to modbus_base::MAX_FRAME_SIZE bytes, so its PDU fits one MBAP frame.
  const size_t pdu_len = this->tx_frame_len_ - 3;
  // Never put a partial MBAP frame on the wire; hold and retry.
  if (this->parent_->available_for_write() < MBAP_HEADER_SIZE + pdu_len) {
    return;
  }
  uint8_t header[MBAP_HEADER_SIZE];
  write_mbap_header(header, txn, this->tx_[0], pdu_len);
  this->parent_->write_array(header, sizeof(header));
  this->parent_->write_array(this->tx_ + 1, pdu_len);
  if (this->server_) {
    this->txn_pending_ = false;
    this->release_turn_();
  } else {
    this->txn_ = txn;
    this->unit_ = this->tx_[0];
    this->function_ = this->tx_[1];
    this->txn_pending_ = true;
  }
  this->consume_tx_(this->tx_frame_len_);
  uart::UARTFlushResult sent = this->parent_->flush();
  // TIMEOUT: still queued on a link that is up.
  if (sent == uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED) {
    note(this->fault_log_, LOG_STR("Send failed"));
    this->txn_pending_ = false;
  }
}

}  // namespace esphome::modbus_tcp_uart
