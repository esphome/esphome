#include "vbus.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cinttypes>

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus");

// Longer payloads are truncated in the verbose hex log rather than growing the stack buffer
// (16 frames * 4 bytes = 64 bytes typical).
static constexpr size_t VBUS_MAX_LOG_BYTES = 64;
static constexpr uint32_t VBUS_RX_IDLE_TIMEOUT_MS = 1500;

void VBus::dump_config() {
  ESP_LOGCONFIG(TAG, "VBus:");
  for (auto *listener : this->listeners_)
    listener->dump_child_config();
}

// Payload bytes are transmitted with bit 7 cleared; the septet byte carries the stripped bits,
// least significant bit first, for the `count` bytes starting at `start`.
static void septet_spread(uint8_t *data, int start, int count, uint8_t septet) {
  for (int i = 0; i < count; i++, septet >>= 1) {
    if (septet & 1)
      data[start + i] |= 0x80;
  }
}

// The checksum byte is part of the checksummed range, so a valid block sums back to zero.
static bool checksum(const uint8_t *data, int count) {
  uint8_t csum = 0x7f;
  for (int i = 0; i < count; i++)
    csum = (csum - data[i]) & 0x7f;
  return csum == 0;
}

void VBus::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  // A delayed loop can still complete a partial frame with data waiting in the UART RX buffer.
  const size_t available = this->available();
#ifdef USE_VBUS_TX
  if (this->transmitter_ != nullptr)
    this->transmitter_->observe_rx(available);
#endif
  if (available == 0) {
    if (this->state_ != ParseState::PARSE_STATE_IDLE && now - this->last_rx_ms_ >= VBUS_RX_IDLE_TIMEOUT_MS) {
      this->state_ = ParseState::PARSE_STATE_IDLE;
      this->buffer_.clear();
    }
    return;
  }

  auto on_byte = [this, now](uint8_t c) {
    this->last_rx_ms_ = now;
#ifdef USE_VBUS_TX
    if (this->transmitter_ != nullptr)
      this->transmitter_->observe_byte(c);
#endif
    if (c == 0xaa) {
      this->state_ = ParseState::PARSE_STATE_HEADER;
      this->buffer_.clear();
      return;
    }
    if (c & 0x80) {
      this->state_ = ParseState::PARSE_STATE_IDLE;
      return;
    }
    if (this->state_ == ParseState::PARSE_STATE_IDLE)
      return;

    if (this->state_ == ParseState::PARSE_STATE_HEADER) {
      this->buffer_.push_back(c);
      if (this->buffer_.size() < 7)
        return;
      if (this->buffer_.size() == 7) {
        this->protocol_ = this->buffer_[4];
        this->source_ = encode_value_le<uint16_t>(this->buffer_.data() + 2);
        this->dest_ = encode_value_le<uint16_t>(this->buffer_.data());
        this->command_ = encode_value_le<uint16_t>(this->buffer_.data() + 5);
#ifdef USE_VBUS_TX
        if (this->transmitter_ != nullptr)
          this->transmitter_->on_header(this->protocol_, this->source_, this->dest_);
#endif
      }
      if ((this->protocol_ == 0x20) && (this->buffer_.size() == 15)) {
        this->state_ = ParseState::PARSE_STATE_IDLE;
        if (!checksum(this->buffer_.data(), 15)) {
          ESP_LOGW(TAG, "P2 checksum failed");
          return;
        }
        if (this->buffer_[13] & 0x40) {
          ESP_LOGW(TAG, "Invalid P2 septet");
          return;
        }
        septet_spread(this->buffer_.data(), 7, 6, this->buffer_[13]);
        uint16_t id = encode_value_le<uint16_t>(this->buffer_.data() + 7);
        uint32_t value = encode_uint32(this->buffer_[12], this->buffer_[11], this->buffer_[10], this->buffer_[9]);
        ESP_LOGV(TAG, "P2 C%04x %04x->%04x: %04x %04" PRIx32 " (%" PRIu32 ")", this->command_, this->source_,
                 this->dest_, id, value, value);
#ifdef USE_VBUS_TX
        if (this->transmitter_ != nullptr)
          this->transmitter_->on_datagram(this->command_, this->source_, this->dest_, id, value);
#endif
#ifdef USE_VBUS_DATAGRAM
        this->datagram_callback_.call(this->command_, this->source_, this->dest_, id, value);
#endif
      } else if ((this->protocol_ == 0x10) && (this->buffer_.size() == 9)) {
        if (!checksum(this->buffer_.data(), 9)) {
          ESP_LOGW(TAG, "P1 checksum failed");
          this->state_ = ParseState::PARSE_STATE_IDLE;
          return;
        }
        this->frames_ = this->buffer_[7];
        if (this->frames_) {
          this->state_ = ParseState::PARSE_STATE_FRAMES;
          this->cframe_ = 0;
          this->fbcount_ = 0;
          this->buffer_.clear();
        } else {
          this->state_ = ParseState::PARSE_STATE_IDLE;
          ESP_LOGV(TAG, "P1 empty message");
        }
      } else if (this->buffer_.size() > 15) {
        ESP_LOGW(TAG, "Unknown protocol 0x%02x, discarding", this->protocol_);
        this->state_ = ParseState::PARSE_STATE_IDLE;
      }
      return;
    }

    if (this->state_ == ParseState::PARSE_STATE_FRAMES) {
      this->fbytes_[this->fbcount_++] = c;
      if (this->fbcount_ < 6)
        return;
      this->fbcount_ = 0;
      if (!checksum(this->fbytes_, 6)) {
        // Dropping just this frame would shift every later frame into the wrong payload offset.
        ESP_LOGW(TAG, "Frame checksum failed");
        this->state_ = ParseState::PARSE_STATE_IDLE;
        return;
      }
      septet_spread(this->fbytes_, 0, 4, this->fbytes_[4]);
      for (int i = 0; i < 4; i++)
        this->buffer_.push_back(this->fbytes_[i]);
      if (++this->cframe_ < this->frames_)
        return;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
      char hex_buf[format_hex_size(VBUS_MAX_LOG_BYTES)];
      size_t log_bytes = std::min(this->buffer_.size(), static_cast<size_t>(VBUS_MAX_LOG_BYTES));
#endif
      ESP_LOGV(TAG, "P1 C%04x %04x->%04x: %s", this->command_, this->source_, this->dest_,
               format_hex_to(hex_buf, this->buffer_.data(), log_bytes));
      for (auto &listener : this->listeners_)
        listener->on_message(this->command_, this->source_, this->dest_, this->buffer_);
      this->state_ = ParseState::PARSE_STATE_IDLE;
      return;
    }
  };
#ifdef USE_VBUS_TX
  // Keep queued bytes visible to bus-grant and collision checks.
  if (this->transmitter_ != nullptr) {
    this->read_available<1>(on_byte, available);
    return;
  }
#endif
  this->read_available(on_byte, available);
}

bool VBusListener::check_payload_size_(size_t actual, size_t expected) {
  if (actual >= expected)
    return true;
  if (this->short_payload_log_.allow(App.get_loop_component_start_time())) {
    ESP_LOGW(TAG, "VBus payload too short: %zu bytes, expected at least %zu", actual, expected);
  }
  return false;
}

static void dump_filter_value(const LogString *label, uint16_t value) {
  if (value == 0xffff) {
    ESP_LOGCONFIG(TAG, "  %s: ANY", LOG_STR_ARG(label));
  } else {
    ESP_LOGCONFIG(TAG, "  %s: 0x%04x", LOG_STR_ARG(label), value);
  }
}

void VBusListener::dump_filter_() {
  dump_filter_value(LOG_STR("Source address"), this->source_);
  dump_filter_value(LOG_STR("Dest address"), this->dest_);
  dump_filter_value(LOG_STR("Command"), this->command_);
}

void VBusListener::on_message(uint16_t command, uint16_t source, uint16_t dest, const std::vector<uint8_t> &message) {
  if ((this->command_ != 0xffff) && (this->command_ != command))
    return;
  if ((this->source_ != 0xffff) && (this->source_ != source))
    return;
  if ((this->dest_ != 0xffff) && (this->dest_ != dest))
    return;
  this->handle_message(message);
}

}  // namespace esphome::vbus
