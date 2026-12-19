#include "serial_api.h"

#include "esphome/components/api/api_server.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

namespace esphome::serial_api {

ESPHOME_LOG_TAG(TAG, "serial_api");

static constexpr uint8_t MAGIC[MAGIC_SIZE] = {'E', 'S', 'P', 'A', 'P', 'I'};
static constexpr size_t TYPE_OFFSET = MAGIC_SIZE;
static constexpr size_t ARGUMENT_OFFSET = MAGIC_SIZE + 1;
static constexpr size_t LENGTH_OFFSET = MAGIC_SIZE + 2;
// A frame that stops arriving for this long is given up, so the next one is not read as its payload
static constexpr uint32_t FRAME_TIMEOUT_MS = 1000;
// Bytes held as a possible magic may end another reader's packet, which must not wait long for them
static constexpr uint32_t MAGIC_TIMEOUT_MS = 50;
// Most bytes read from the port in one loop pass
static constexpr size_t READ_BUDGET = 8 * MAX_PAYLOAD;
// Payload of the frames sent to the port; small enough to build on the stack
static constexpr size_t TX_PAYLOAD = 256;
static constexpr uint8_t TX_FRAMES_PER_LOOP = 8;
// DATA frames leave room for one OPEN or CLOSE frame, which a full port would drop
static constexpr size_t TX_RESERVED = 2 * (HEADER_SIZE + CRC_SIZE);
#ifdef USE_SERIAL_API_BAUD_RATE_WARNING
static constexpr uint32_t RECOMMENDED_BAUD_RATE = 115200;
#endif

void SerialAPI::setup() {
  this->link_.set_host("127.0.0.1");
  this->link_.set_port(api::global_api_server->get_port());
  // The link never retries on its own: each connection starts with an OPEN frame
  this->link_.set_reconnect_interval(0);
  this->link_.begin(TAG);
}

void SerialAPI::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Serial API:\n"
                "  API Port: %u\n"
                "  Passthrough: %s",
                this->link_.port(), YESNO(this->passthrough_ != nullptr));
#ifdef USE_SERIAL_API_BAUD_RATE_WARNING
  if (this->parent_->get_baud_rate() < RECOMMENDED_BAUD_RATE) {
    ESP_LOGW(TAG, "  Baud rate %" PRIu32 " is below %" PRIu32 "; log lines may be dropped and large transfers are slow",
             this->parent_->get_baud_rate(), RECOMMENDED_BAUD_RATE);
  }
#endif
}

void SerialAPI::on_shutdown() {
  if (this->state_ != SessionState::SESSION_STATE_IDLE) {
    this->close_(CloseReason::CLOSE_REASON_ENDED, true);
  }
}

void SerialAPI::loop() {
  if (!this->parent_->is_connected()) {
    if (this->state_ != SessionState::SESSION_STATE_IDLE) {
      this->close_(CloseReason::CLOSE_REASON_ENDED, false);
    }
    // The rest of a frame the host was sending will not come, and would swallow the next host's OPEN
    this->pos_ = 0;
    this->discard_available();
    return;
  }
  if (this->state_ == SessionState::SESSION_STATE_CONNECTING) {
    this->link_.poll();
    if (this->link_.connected()) {
      this->state_ = SessionState::SESSION_STATE_OPEN;
      this->send_control_(FrameType::FRAME_TYPE_OPEN, PROTOCOL_VERSION);
    } else if (!this->link_.connecting()) {
      this->close_(CloseReason::CLOSE_REASON_UNAVAILABLE, true);
    }
  }
  this->read_port_();
  if (this->state_ != SessionState::SESSION_STATE_OPEN) {
    return;
  }
  this->link_.flush_tx();
  if (this->link_rx_pending_ || this->link_.ready()) {
    this->read_link_();
  }
  if (!this->link_.connected()) {
    this->close_(CloseReason::CLOSE_REASON_ENDED, true);
  }
}

void SerialAPI::read_port_() {
  size_t budget = READ_BUDGET;
  while (budget != 0) {
    const size_t available = this->available();
    if (available == 0) {
      const uint32_t timeout = this->pos_ < MAGIC_SIZE ? MAGIC_TIMEOUT_MS : FRAME_TIMEOUT_MS;
      if (this->pos_ != 0 && App.get_loop_component_start_time() - this->last_rx_ms_ > timeout) {
        const size_t held = this->pos_;
        this->pos_ = 0;
        if (held < MAGIC_SIZE) {
          this->forward_(this->header_, held);
        } else {
          this->bad_frame_();
        }
      }
      return;
    }
    this->last_rx_ms_ = App.get_loop_component_start_time();
    if (this->pos_ < HEADER_SIZE) {
      uint8_t byte;
      if (!this->read_byte(&byte)) {
        return;
      }
      budget--;
      this->on_header_byte_(byte);
      continue;
    }
    const size_t payload_end = HEADER_SIZE + this->payload_len_;
    if (this->pos_ < payload_end) {
      // The payload goes to the start of the link's buffer, so what that still holds must leave first.
      // Not reading here leaves the bytes in the port, which makes a port with flow control hold the sender.
      if (this->pos_ == HEADER_SIZE && !this->link_.flush_tx()) {
        return;
      }
      const size_t count = std::min({available, payload_end - this->pos_, budget});
      if (!this->read_array(this->link_.tx_tail() + (this->pos_ - HEADER_SIZE), count)) {
        return;
      }
      this->pos_ += count;
      budget -= count;
      continue;
    }
    if (!this->read_byte(&this->crc_[this->pos_ - payload_end])) {
      return;
    }
    budget--;
    if (++this->pos_ == payload_end + CRC_SIZE) {
      this->pos_ = 0;
      this->on_frame_();
    }
  }
}

void SerialAPI::on_header_byte_(uint8_t byte) {
  if (this->pos_ < MAGIC_SIZE && byte != MAGIC[this->pos_]) {
    // Not a frame after all: the bytes held back as a possible magic belong to the other reader
    this->forward_(this->header_, this->pos_);
    this->pos_ = 0;
    // The magic's first byte does not occur again inside it, so only this byte can start a new one
    if (byte != MAGIC[0]) {
      this->forward_(&byte, 1);
      return;
    }
  }
  this->header_[this->pos_++] = byte;
  if (this->pos_ != HEADER_SIZE) {
    return;
  }
  this->payload_len_ = encode_uint16(this->header_[LENGTH_OFFSET + 1], this->header_[LENGTH_OFFSET]);
  if (this->payload_len_ > MAX_PAYLOAD) {
    this->pos_ = 0;
    this->bad_frame_();
  }
}

void SerialAPI::on_frame_() {
  uint16_t crc = crc16(this->header_ + MAGIC_SIZE, HEADER_SIZE - MAGIC_SIZE);
  crc = crc16(this->link_.tx_tail(), this->payload_len_, crc);
  if (crc != encode_uint16(this->crc_[1], this->crc_[0])) {
    this->bad_frame_();
    return;
  }
  const uint8_t argument = this->header_[ARGUMENT_OFFSET];
  switch (static_cast<FrameType>(this->header_[TYPE_OFFSET])) {
    case FrameType::FRAME_TYPE_OPEN:
      this->open_();
      break;
    case FrameType::FRAME_TYPE_DATA:
      if (this->state_ != SessionState::SESSION_STATE_OPEN) {
        // Also tells a host that missed a CLOSE frame that its session is gone
        this->close_(CloseReason::CLOSE_REASON_NO_SESSION, true);
      } else if (!this->link_.connected()) {
        this->close_(CloseReason::CLOSE_REASON_ENDED, true);
      } else if (argument != this->rx_sequence_) {
        this->bad_frame_();
      } else {
        this->rx_sequence_++;
        this->link_.tx_commit(this->payload_len_);
        this->link_.flush_tx();
      }
      break;
    case FrameType::FRAME_TYPE_CLOSE:
      this->close_(CloseReason::CLOSE_REASON_ENDED, false);
      break;
    default:
      // Left for later versions of the protocol
      break;
  }
}

// A lost or damaged frame leaves a gap in the API's byte stream, which only a new session repairs.
void SerialAPI::bad_frame_() {
  if (this->state_ != SessionState::SESSION_STATE_IDLE) {
    this->close_(CloseReason::CLOSE_REASON_BAD_FRAME, true);
  }
}

void SerialAPI::forward_(const uint8_t *data, size_t len) {
  if (this->passthrough_ != nullptr) {
    // Dropped when its reader is not keeping up: holding them back would stall the API too
    this->passthrough_->inject_rx(data, len);
  }
}

void SerialAPI::read_link_() {
  uint8_t frame[HEADER_SIZE + TX_PAYLOAD + CRC_SIZE];
  for (uint8_t i = 0; i < TX_FRAMES_PER_LOOP; i++) {
    // Take from the link only what the port accepts now, so TCP flow control holds the API server back
    const size_t room = this->parent_->available_for_write();
    if (room <= TX_RESERVED) {
      this->link_rx_pending_ = true;
      return;
    }
    const size_t want = std::min(room - TX_RESERVED, TX_PAYLOAD);
    const ssize_t count = this->link_.read(frame + HEADER_SIZE, want);
    if (count <= 0) {
      this->link_rx_pending_ = false;
      return;
    }
    this->send_frame_(FrameType::FRAME_TYPE_DATA, this->tx_sequence_++, frame, count);
    this->link_rx_pending_ = static_cast<size_t>(count) == want;
    // A port that cannot tell its free space blocks in the write, so it gets one frame per loop pass
    if (!this->link_rx_pending_ || room == SIZE_MAX) {
      return;
    }
  }
}

// frame holds len payload bytes after HEADER_SIZE bytes this fills in, with room for the CRC behind them.
void SerialAPI::send_frame_(FrameType type, uint8_t argument, uint8_t *frame, size_t len) {
  memcpy(frame, MAGIC, MAGIC_SIZE);
  frame[TYPE_OFFSET] = static_cast<uint8_t>(type);
  frame[ARGUMENT_OFFSET] = argument;
  frame[LENGTH_OFFSET] = len & 0xFF;
  frame[LENGTH_OFFSET + 1] = len >> 8;
  const uint16_t crc = crc16(frame + MAGIC_SIZE, HEADER_SIZE - MAGIC_SIZE + len);
  frame[HEADER_SIZE + len] = crc & 0xFF;
  frame[HEADER_SIZE + len + 1] = crc >> 8;
  // One write, so a port that takes all of a write or nothing never sends half a frame
  this->write_array(frame, HEADER_SIZE + len + CRC_SIZE);
}

void SerialAPI::send_control_(FrameType type, uint8_t argument) {
  uint8_t frame[HEADER_SIZE + CRC_SIZE];
  this->send_frame_(type, argument, frame, 0);
}

void SerialAPI::open_() {
  // An OPEN during a session is a host that started over
  this->link_.close();
  this->rx_sequence_ = 0;
  this->tx_sequence_ = 0;
  this->link_rx_pending_ = false;
  this->state_ = SessionState::SESSION_STATE_CONNECTING;
}

void SerialAPI::close_(CloseReason reason, bool notify) {
  if (this->state_ != SessionState::SESSION_STATE_IDLE) {
    ESP_LOGD(TAG, "Session closed: reason %u", static_cast<uint8_t>(reason));
    this->link_.close();
    this->state_ = SessionState::SESSION_STATE_IDLE;
  }
  if (notify) {
    this->send_control_(FrameType::FRAME_TYPE_CLOSE, static_cast<uint8_t>(reason));
  }
}

}  // namespace esphome::serial_api
