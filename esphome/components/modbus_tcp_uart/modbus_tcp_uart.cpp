#include "modbus_tcp_uart.h"

#include "esphome/components/tcp_uart/tcp_uart.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstring>

namespace esphome::modbus_tcp_uart {

ESPHOME_LOG_TAG(TAG, "modbus_tcp_uart");

// A peer sends a whole frame and then waits. After this much quiet the next byte starts a frame.
static constexpr uint32_t RESYNC_QUIET_MS = 100;

void ModbusTcpUart::note_drop_(const LogString *message) {
  if (this->drop_log_.allow(App.get_loop_component_start_time())) {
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
  this->tx_hold_logged_ = false;
}

void ModbusTcpUart::consume_tx_(size_t len) {
  this->tx_len_ = static_cast<uint16_t>(this->tx_len_ - len);
  std::memmove(this->tx_, this->tx_ + len, this->tx_len_);
  this->tx_frame_len_ = 0;
  this->tx_hold_logged_ = false;
}

void ModbusTcpUart::loop() {
  bool up = this->is_connected();
  if (!up) {
    // Fewer bytes than the last frame: the reader has read a part of it. The rest stays, so the reader never holds
    // a part of a frame that the next frame would join.
    const size_t left = this->available();
    const bool started = left != 0 && left < this->rx_last_len_;
    if (this->link_was_up_ &&
        (this->txn_pending_ || this->tx_len_ != 0 || (left != 0 && !started) || this->tcp_len_ != 0)) {
      ESP_LOGW(TAG, "Link down, dropped the Modbus frame in flight");
    }
    this->link_was_up_ = false;
    this->resync_ = false;
    this->tcp_len_ = 0;
    // A request the reader has begun to read but not answered stays open, so its late reply cannot reach the next
    // connection.
    this->orphan_ = this->server_ && this->txn_pending_ && (left == 0 || started) && this->tx_len_ == 0;
    this->clear_tx_();
    if (!started) {
      this->rx_.clear();
    }
    this->txn_pending_ = this->orphan_;
    return;
  }
  this->link_was_up_ = true;
  if (this->tx_frame_len_ != 0) {
    this->send_tx_(0);
  }
  this->read_parent_();
}

void ModbusTcpUart::write_array(const uint8_t *data, size_t len) {
  this->debug_tx_(data, len);
  // The new request is still buffered, so this write answers the previous one.
  if (this->server_ && this->available() != 0) {
    this->note_drop_(LOG_STR("Reply to the previous request, dropped"));
    return;
  }
  // A held frame is replaced by the next write.
  if (this->tx_frame_len_ != 0) {
    this->note_drop_(LOG_STR("Dropping a held Modbus frame"));
    this->consume_tx_(this->tx_frame_len_);
  }
  size_t frame_len = 0;
  if (this->tx_len_ != 0) {
    // The part goes on in this write when the two together are a frame, even if this write holds a frame by itself.
    const bool fits = this->tx_len_ + len <= sizeof(this->tx_);
    bool continues = false;
    if (fits) {
      std::memcpy(this->tx_ + this->tx_len_, data, len);
      continues = take_rtu(this->tx_, this->tx_len_ + len, this->server_, &frame_len) == Take::TAKE_FRAME;
    }
    if (!fits || (!continues && take_rtu(data, len, this->server_, &frame_len) == Take::TAKE_FRAME)) {
      this->note_drop_(LOG_STR("Part of a Modbus frame dropped"));
      this->tx_len_ = 0;
    }
  }
  if (len > sizeof(this->tx_)) {
    this->note_drop_(LOG_STR("Not a Modbus frame, dropped"));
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
      size_t frame_len = 0;
      const Take take = take_rtu(this->tx_, this->tx_len_, this->server_, &frame_len);
      if (take == Take::TAKE_NEED_MORE) {
        return;
      }
      if (take == Take::TAKE_BAD) {
        if (held == 0) {
          this->note_drop_(LOG_STR("Not a Modbus frame, dropped"));
          this->tx_len_ = 0;
          return;
        }
        // Not a frame with the earlier part: try the write alone.
        this->note_drop_(LOG_STR("Part of a Modbus frame dropped"));
        this->consume_tx_(held);
        held = 0;
        continue;
      }
      this->tx_frame_len_ = static_cast<uint16_t>(frame_len);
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
  if (this->tcp_len_ != 0) {
    this->deliver_mbap_();
  }
  if (this->resync_) {
    // tcp_len_ is 0 while resyncing, so tcp_buf_ takes the discarded bytes.
    const size_t have = this->parent_->available();
    if (have != 0) {
      if (!this->parent_->read_array(this->tcp_buf_, std::min(have, sizeof(this->tcp_buf_)))) {
        this->note_drop_(LOG_STR("Read failed"));
      }
      this->resync_from_ms_ = App.get_loop_component_start_time();
      return;
    }
    if (App.get_loop_component_start_time() - this->resync_from_ms_ < RESYNC_QUIET_MS) {
      return;
    }
    this->resync_ = false;
  }
  size_t room = sizeof(this->tcp_buf_) - this->tcp_len_;
  // A full buffer holds a whole frame that waits for the reader.
  if (room == 0) {
    return;
  }
  size_t have = this->parent_->available();
  if (have == 0) {
    return;
  }
  size_t n = std::min(room, have);
  if (!this->parent_->read_array(this->tcp_buf_ + this->tcp_len_, n)) {
    this->note_drop_(LOG_STR("Read failed"));
    return;
  }
  this->tcp_len_ += static_cast<uint16_t>(n);
  this->deliver_mbap_();
}

void ModbusTcpUart::deliver_mbap_() {
  // frame.pdu points into tcp_buf_. Copy it out before the tail slides.
  uint16_t pos = 0;
  while (pos < this->tcp_len_) {
    Mbap frame;
    size_t used = 0;
    size_t left = static_cast<size_t>(this->tcp_len_ - pos);
    switch (take_mbap(this->tcp_buf_ + pos, left, &frame, &used)) {
      case Take::TAKE_NEED_MORE:
        used = 0;
        break;
      case Take::TAKE_BAD: {
        // [TCP 4.4.2.2] discards only the bad frame. A usable length says where it ends.
        if (used == 0) {
          // No frame boundary; a header found mid-frame would reach the hub with a valid CRC.
          this->note_drop_(LOG_STR("Invalid MBAP length, dropped until the stream is quiet"));
          this->tcp_len_ = 0;
          this->resync_ = true;
          this->resync_from_ms_ = App.get_loop_component_start_time();
          return;
        }
        used = used <= left ? used : 0;
        if (used != 0) {
          this->note_drop_(LOG_STR("Invalid MBAP protocol id, frame skipped"));
        }
        break;
      }
      case Take::TAKE_FRAME: {
        if (this->server_) {
          // One request at a time, until the last one is answered or overdue.
          uint32_t now = App.get_loop_component_start_time();
          bool busy = this->available() != 0 || this->txn_pending_;
          if (busy && now - this->request_ms_ < this->reply_timeout_ms_) {
            used = 0;
            break;
          }
          if (busy) {
            this->note_drop_(LOG_STR("Unanswered request replaced"));
            this->rx_.clear();
            this->clear_tx_();
            this->txn_pending_ = false;
          }
          // The hub would wait for another device's reply to it, and none is on this link.
          if (frame.unit != 0 && this->units_ != nullptr && !this->serves_unit_(frame.unit)) {
            if (this->drop_log_.allow(now)) {
              ESP_LOGW(TAG, "No server for unit %u, request dropped", frame.unit);
            }
            break;
          }
          this->request_ms_ = now;
          this->orphan_ = false;
          // Address 0 is a broadcast. Nothing answers it.
          if (frame.unit != 0) {
            this->txn_ = frame.txn;
            this->unit_ = frame.unit;
            this->function_ = frame.pdu[0];
            this->txn_pending_ = true;
          }
          if (!this->inject_rtu_(frame.unit, frame.pdu, frame.pdu_len)) {
            this->txn_pending_ = false;
            this->note_drop_(LOG_STR("RX buffer full, dropped the request"));
          }
          break;
        }
        if (!this->txn_pending_ || frame.txn != this->txn_) {
          if (this->drop_log_.allow(App.get_loop_component_start_time())) {
            ESP_LOGW(TAG, "Dropped transaction %u, expected %u", frame.txn, this->txn_);
          }
          break;
        }
        // [TCP 4.4.1.3] The client discards the response's unit. The hub expects the address it asked.
        this->txn_pending_ = false;
        if (!this->inject_rtu_(this->unit_, frame.pdu, frame.pdu_len)) {
          this->note_drop_(LOG_STR("RX buffer full, dropped the response"));
        }
        break;
      }
    }
    if (used == 0) {
      break;
    }
    pos = static_cast<uint16_t>(pos + used);
  }
  if (pos == 0) {
    return;
  }
  this->tcp_len_ = static_cast<uint16_t>(this->tcp_len_ - pos);
  if (this->tcp_len_ != 0) {
    std::memmove(this->tcp_buf_, this->tcp_buf_ + pos, this->tcp_len_);
  }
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
  return true;
}

// Sends the whole frame at the front of tx_, or keeps it there while the transport has no room.
void ModbusTcpUart::send_rtu_as_mbap_() {
  if (!this->is_connected()) {
    this->note_drop_(LOG_STR("Not connected, dropped the Modbus frame"));
    this->clear_tx_();
    if (this->server_) {
      this->txn_pending_ = false;
    }
    return;
  }
  uint16_t txn;
  if (this->server_) {
    // A late reply to an earlier request, or one from another unit, must not take this request's id.
    if (!this->txn_pending_ || this->tx_[0] != this->unit_ || (this->tx_[1] & ~EXCEPTION_FLAG) != this->function_) {
      this->note_drop_(LOG_STR("Reply without a matching request, dropped"));
      this->consume_tx_(this->tx_frame_len_);
      return;
    }
    if (this->orphan_) {
      this->note_drop_(LOG_STR("Reply to a request from a closed connection, dropped"));
      this->consume_tx_(this->tx_frame_len_);
      this->txn_pending_ = false;
      return;
    }
    txn = this->txn_;
  } else {
    txn = this->txn_ == 0xFFFF ? 1 : static_cast<uint16_t>(this->txn_ + 1);
  }
  // The frame comes from take_rtu(): 4 to RTU_MAX_SIZE bytes, so its PDU fits one MBAP frame.
  const size_t pdu_len = this->tx_frame_len_ - 3;
  // Never put a partial MBAP frame on the wire; hold and retry.
  if (this->parent_->available_for_write() < MBAP_HEADER_SIZE + pdu_len) {
    if (!this->tx_hold_logged_) {
      this->tx_hold_logged_ = true;
      ESP_LOGD(TAG, "TX buffer full, holding the Modbus frame");
    }
    return;
  }
  uint8_t header[MBAP_HEADER_SIZE];
  write_mbap_header(header, txn, this->tx_[0], pdu_len);
  // Both parts are queued; the flush below sends them together.
  this->parent_->write_array(header, sizeof(header));
  this->parent_->write_array(this->tx_ + 1, pdu_len);
  if (this->server_) {
    this->txn_pending_ = false;
  } else {
    this->txn_ = txn;
    this->unit_ = this->tx_[0];
    this->txn_pending_ = true;
  }
  this->consume_tx_(this->tx_frame_len_);
  // Send now, not on the next pass.
  uart::UARTFlushResult sent = this->parent_->flush();
  // TIMEOUT: still queued on a link that is up.
  if (sent == uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED) {
    this->note_drop_(LOG_STR("Send failed"));
    if (!this->server_) {
      this->txn_pending_ = false;
    }
  }
}

}  // namespace esphome::modbus_tcp_uart
