#include "esphome/core/defines.h"
#ifdef USE_VBUS_TX

#include "vbus_tx.h"
#include "vbus.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include <array>
#include <cinttypes>
#include <utility>

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus.tx");
static constexpr uint32_t MAX_RX_AGE_MS = 50;
static constexpr uint32_t CONTENTION_MS = 100;
static constexpr uint32_t GRANT_WAIT_MS = 10000;
// A 16-byte datagram takes 16.7 ms at 9600 baud.
static constexpr uint32_t FRAME_TIME_MS = 20;
// After sending, allow one frame on the wire, one late loop, and the release frame.
static constexpr uint32_t RELEASE_MARGIN_MS = 2 * FRAME_TIME_MS + MAX_RX_AGE_MS;

static bool requires_reply(uint16_t command) { return command == 0x0200 || command == 0x0300 || command == 0x0400; }

static bool valid_request(uint16_t command, bool expect_reply) {
  return (command & 0x8080) == 0 && command != 0x0500 && command != 0x0600 &&
         (expect_reply || !requires_reply(command));
}

#ifdef USE_VBUS_SEND_ACTION
bool VBusTransmitter::request_datagram(uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply,
                                       std::optional<uint16_t> destination, DatagramResponseHandler response,
                                       DatagramErrorHandler error) {
  if (!valid_request(command, expect_reply) ||
      (destination && (*destination == 0 || (*destination & 0x8080) || *destination == this->source_))) {
    ESP_LOGW(TAG, "Invalid datagram destination, command or reply mode");
    if (error != nullptr)
      error("invalid_request");
    return false;
  }
  if (!this->request_bus()) {
    ESP_LOGW(TAG, "Datagram rejected: transmitter busy or stopped");
    if (error != nullptr)
      error(this->stopped_ ? "stopped" : "busy");
    return false;
  }
  this->frame_command_ = command;
  this->frame_value_id_ = value_id;
  this->frame_value_ = value;
  this->frame_destination_ = destination.value_or(0);
  this->response_ = response;
  this->error_ = error;
  this->pending_send_ = expect_reply ? PendingSend::EXPECT_REPLY : PendingSend::ONE_WAY;
  return true;
}
#endif

void VBusTransmitter::setup() {
  // An automation may have requested the bus before transmitter setup.
  if (this->state_ == State::STATE_IDLE)
    this->disable_loop();
}

void VBusTransmitter::dump_config() {
  ESP_LOGCONFIG(TAG, "VBus TX:\n  Source: 0x%04x\n  Grant source filter: 0x%04x\n  Lease: %" PRIu32 " ms",
                this->source_, this->grant_filter_, this->lease_duration_ms_);
}

bool VBusTransmitter::request_bus() {
  if (!this->can_request_bus())
    return false;
  this->requested_at_ = App.get_loop_component_start_time();
  if (!this->observed_ || this->receiver_->available() != 0 || this->receiver_->state_ != 0) {
    this->rx_fresh_ = false;
    this->packet_fresh_ = false;
  }
  this->state_ = State::STATE_WAIT_GRANT;
  this->enable_loop();
  return true;
}

bool VBusTransmitter::has_bus() const {
  const uint32_t now = App.get_loop_component_start_time();
  return this->state_ == State::STATE_OWNED && !this->release_pending_ && this->observed_ &&
         now - this->observed_at_ <= MAX_RX_AGE_MS &&
         now - this->granted_at_ < this->lease_duration_ms_ - RELEASE_MARGIN_MS;
}

bool VBusTransmitter::owns_bus(uint32_t grant_id) const {
  const uint32_t now = App.get_loop_component_start_time();
  return grant_id == this->grant_id_ && this->state_ == State::STATE_OWNED && this->observed_ &&
         now - this->observed_at_ <= MAX_RX_AGE_MS &&
         now - this->granted_at_ < this->lease_duration_ms_ - FRAME_TIME_MS;
}

bool VBusTransmitter::has_time(uint32_t grant_id, uint32_t duration) const {
  const uint32_t elapsed = App.get_loop_component_start_time() - this->granted_at_;
  return grant_id == this->grant_id_ && this->has_bus() &&
         duration < this->lease_duration_ms_ - RELEASE_MARGIN_MS - elapsed;
}

bool VBusTransmitter::can_send_() {
  auto *uart = this->receiver_->parent_;
  if (!uart->is_connected()) {
    // Even a disconnect seen only at send time invalidates this grant.
    this->observed_ = false;
    this->stop_();
    return false;
  }
  const uint32_t now = App.get_loop_component_start_time();
  return this->observed_ && now - this->observed_at_ <= MAX_RX_AGE_MS && this->rx_fresh_ && !this->packet_pending_ &&
         this->reply_state_ == ReplyState::NONE && this->receiver_->state_ == 0 && !this->receiver_->available() &&
         (!this->sent_ || now - this->sent_at_ >= FRAME_TIME_MS) && uart->available_for_write() >= 16;
}

bool VBusTransmitter::send_datagram(uint32_t grant_id, uint16_t command, uint16_t value_id, uint32_t value,
                                    bool expect_reply) {
  if (!valid_request(command, expect_reply) || grant_id != this->grant_id_ || !this->has_bus() || !this->can_send_()) {
    ESP_LOGW(TAG, "Datagram not sent: invalid command/grant/reply mode, no lease or busy bus");
    return false;
  }
  this->send_(this->grant_source_, command, value_id, value, expect_reply);
  return true;
}

void VBusTransmitter::send_(uint16_t destination, uint16_t command, uint16_t value_id, uint32_t value,
                            bool expect_reply) {
  std::array<uint8_t, 16> bytes{};
  bytes[0] = 0xaa;
  bytes[5] = 0x20;
  put_le16(bytes.data() + 1, destination);
  put_le16(bytes.data() + 3, this->source_);
  put_le16(bytes.data() + 6, command);
  put_le16(bytes.data() + 8, value_id);
  put_le32(bytes.data() + 10, value);
  for (size_t i = 0; i < 6; ++i) {
    bytes[14] |= (bytes[8 + i] >> 7) << i;
    bytes[8 + i] &= 0x7f;
  }
  uint8_t sum = 0x7f;
  for (size_t i = 1; i < 15; ++i)
    sum = (sum - bytes[i]) & 0x7f;
  bytes[15] = sum;
  this->frame_destination_ = destination;
  this->sent_at_ = App.get_loop_component_start_time();
  this->frame_command_ = command;
  this->frame_value_id_ = value_id;
  this->frame_value_ = value;
  this->sent_ = true;
  this->reply_state_ = expect_reply ? ReplyState::PENDING : ReplyState::NONE;
  this->receiver_->write_array(bytes);
#ifdef USE_VBUS_CS_PLUS
  if (command == 0x0300)
    ++this->read_count_;
#ifdef USE_VBUS_CS_PLUS_WRITE
  if (command == 0x0200 || command == 0x0400)
    ++this->write_count_;
#endif
#endif
}

void VBusTransmitter::stop_(const char *reason) {
  if (this->state_ == State::STATE_REPORT_ERROR)
    return;
  this->state_ = State::STATE_IDLE;
  if (this->reply_state_ == ReplyState::PENDING && !this->stopped_) {
    ESP_LOGW(TAG, "No reply for command 0x%04x, value ID %u: %s", this->frame_command_, this->frame_value_id_, reason);
  }
#ifdef USE_VBUS_SEND_ACTION
  if (this->pending_send_ != PendingSend::NONE && !this->stopped_) {
    ESP_LOGW(TAG, "Datagram not sent: %s", reason);
  }
  this->pending_send_ = PendingSend::NONE;
  this->response_ = nullptr;
  if (this->error_ != nullptr) {
    // RX can revoke the grant inside the parser. Run user code on the TX loop turn.
    this->error_reason_ = reason;
    this->state_ = State::STATE_REPORT_ERROR;
  }
#endif
  this->release_pending_ = false;
  this->reply_state_ = ReplyState::NONE;
}

void VBusTransmitter::release_bus(uint32_t grant_id, bool timed_out) {
  if (this->state_ == State::STATE_OWNED && grant_id == this->grant_id_) {
    this->release_pending_ = true;
    if (timed_out && this->reply_state_ == ReplyState::PENDING)
      this->reply_state_ = ReplyState::TIMED_OUT;
  } else if (this->state_ != State::STATE_OWNED && grant_id == 0) {
    this->stop_();
  }
}

void VBusTransmitter::on_shutdown() {
  this->stopped_ = true;
  this->stop_("stopped");
#ifdef USE_VBUS_SEND_ACTION
  this->state_ = State::STATE_IDLE;
  if (this->error_ != nullptr)
    std::exchange(this->error_, nullptr)(this->error_reason_);
#endif
}

void VBusTransmitter::observe_rx(size_t available) {
  const uint32_t now = App.get_loop_component_start_time();
  const bool connected = this->receiver_->parent_->is_connected();
  const bool fresh = connected && this->observed_ && now - this->observed_at_ <= MAX_RX_AGE_MS && available <= 32;
  if (!fresh) {
    this->rx_fresh_ = false;
    this->packet_fresh_ = false;
    if (this->state_ == State::STATE_OWNED || this->state_ == State::STATE_CONTEND)
      this->stop_();
  } else if (available == 0) {
    // A backlog stays untrusted until a subsequent pass sees an empty RX queue.
    this->rx_fresh_ = true;
  }
  // The final grant byte can already be in the buffer. Its earliest arrival is
  // bounded by the previous RX check, not by the time the parser decodes it.
  if (this->state_ == State::STATE_WAIT_GRANT)
    this->granted_at_ = this->observed_at_;
  this->observed_ = connected;
  this->observed_at_ = now;
  this->rx_unread_ = available;
}

void VBusTransmitter::observe_byte(uint8_t byte) {
  if (this->rx_unread_ != 0)
    --this->rx_unread_;
  if (this->state_ == State::STATE_CONTEND || (this->state_ == State::STATE_CHECK_RELEASE_ECHO && (byte & 0x80)))
    this->stop_();
  if (byte == 0xaa) {
    this->packet_at_ = App.get_loop_component_start_time();
    this->packet_fresh_ = this->rx_fresh_ && this->state_ == State::STATE_WAIT_GRANT;
    this->packet_pending_ = true;
  } else if ((byte & 0x80) != 0 || this->receiver_->state_ == 0) {
    if (this->state_ == State::STATE_OWNED)
      this->stop_();
  }
}

void VBusTransmitter::on_header(uint8_t protocol, uint16_t source, uint16_t destination) {
  if (this->state_ == State::STATE_WAIT_GRANT && source == this->source_) {
    // A new request may precede the echo of the previous release. Verify that whole frame.
    if (this->release_echo_expected_ && protocol == 0x20 && destination == this->grant_source_ &&
        this->receiver_->command_ == 0x0600) {
      this->state_ = State::STATE_CHECK_RELEASE_ECHO;
    } else {
      ESP_LOGW(TAG, "Unexpected local source 0x%04x (possible duplicate address)", source);
      this->stop_();
    }
  }
  this->release_echo_expected_ = false;
  if (this->state_ != State::STATE_OWNED)
    return;
  const bool reply = source == this->frame_destination_ && destination == this->source_;
  const bool echo = source == this->source_ && destination == this->frame_destination_;
  if (protocol != 0x20 || (!reply && !echo))
    this->stop_();
}

void VBusTransmitter::on_datagram(uint16_t command, uint16_t source, uint16_t destination, uint16_t value_id,
                                  uint32_t value) {
  const uint32_t now = App.get_loop_component_start_time();
  this->packet_pending_ = false;
  if (this->state_ == State::STATE_CHECK_RELEASE_ECHO) {
    if (value_id == 0 && value == 0 && now - this->sent_at_ <= FRAME_TIME_MS + MAX_RX_AGE_MS) {
      this->state_ = State::STATE_WAIT_GRANT;
    } else {
      this->stop_();
    }
    return;
  }
  if (this->state_ == State::STATE_WAIT_GRANT && command == 0x0500 && source != 0 && source != this->source_ &&
      (this->grant_filter_ == 0 || source == this->grant_filter_) &&
      (destination == 0 || destination == this->source_) && value_id == 0 && value == 0 && this->packet_fresh_ &&
      now - this->packet_at_ <= MAX_RX_AGE_MS && now - this->requested_at_ < GRANT_WAIT_MS &&
      !this->receiver_->available()) {
    // Start contention at decode time so buffered RX never shortens it.
    this->grant_source_ = source;
    this->contention_at_ = now;
    this->sent_ = false;
    this->state_ = State::STATE_CONTEND;
  } else if (this->state_ == State::STATE_OWNED &&
             ((source == this->source_ && (!this->sent_ || command != this->frame_command_ ||
                                           value_id != this->frame_value_id_ || value != this->frame_value_)) ||
              command == 0x0500 || command == 0x0600)) {
    this->stop_();
  } else if (this->state_ == State::STATE_OWNED && this->reply_state_ != ReplyState::NONE &&
             source == this->frame_destination_ && destination == this->source_ &&
             now - this->granted_at_ < this->lease_duration_ms_ - FRAME_TIME_MS && this->sent_ &&
             now - this->sent_at_ >= FRAME_TIME_MS &&
             (!requires_reply(this->frame_command_) || (command == 0x0100 && value_id == this->frame_value_id_))) {
    this->reply_state_ = ReplyState::NONE;
#ifdef USE_VBUS_SEND_ACTION
    this->error_ = nullptr;
    if (this->response_ != nullptr)
      std::exchange(this->response_, nullptr)(command, source, value_id, value);
#endif
  }
}

void VBusTransmitter::loop() {
#ifdef USE_VBUS_SEND_ACTION
  if (this->state_ == State::STATE_REPORT_ERROR) {
    this->state_ = State::STATE_IDLE;
    auto error = std::exchange(this->error_, nullptr);
    error(this->error_reason_);
    return;
  }
#endif
  // RX callbacks can stop us while another component is being iterated.
  if (this->state_ == State::STATE_IDLE) {
    this->disable_loop();
    return;
  }
  const uint32_t now = App.get_loop_component_start_time();
  if (this->rx_unread_ != 0) {
    this->rx_fresh_ = false;
    this->packet_fresh_ = false;
    if (this->state_ == State::STATE_OWNED || this->state_ == State::STATE_CONTEND)
      this->stop_();
  }
  if ((this->state_ == State::STATE_WAIT_GRANT || this->state_ == State::STATE_CHECK_RELEASE_ECHO) &&
      now - this->requested_at_ >= GRANT_WAIT_MS) {
    ESP_LOGW(TAG, "Bus grant timed out");
    this->stop_("grant_timeout");
  }
  if (this->state_ != State::STATE_CONTEND && this->state_ != State::STATE_OWNED)
    return;
  if (now - this->granted_at_ >= this->lease_duration_ms_ - FRAME_TIME_MS) {
    // The automatic release at the end of a lease does not set release_pending_.
    if (this->state_ == State::STATE_OWNED && this->reply_state_ == ReplyState::NONE) {
      ESP_LOGW(TAG, "Missed bus release deadline");
    }
    this->stop_(this->reply_state_ != ReplyState::NONE ? "reply_timeout" : "bus_lost");
    return;
  }
  if (now - this->observed_at_ > MAX_RX_AGE_MS) {
    this->stop_();
    return;
  }
  if (this->state_ == State::STATE_CONTEND) {
    if (now - this->contention_at_ < CONTENTION_MS)
      return;
    if (now - this->contention_at_ > CONTENTION_MS + MAX_RX_AGE_MS ||
        now - this->granted_at_ >= this->lease_duration_ms_ - RELEASE_MARGIN_MS || !this->can_send_()) {
      this->stop_();
      return;
    }
    this->state_ = State::STATE_OWNED;
    if (++this->grant_id_ == 0)
      ++this->grant_id_;
#ifdef USE_VBUS_SEND_ACTION
    if (this->pending_send_ != PendingSend::NONE) {
      this->send_(this->frame_destination_ ? this->frame_destination_ : this->grant_source_, this->frame_command_,
                  this->frame_value_id_, this->frame_value_, this->pending_send_ == PendingSend::EXPECT_REPLY);
      if (this->pending_send_ == PendingSend::ONE_WAY) {
        this->response_ = nullptr;
        this->error_ = nullptr;
      }
      this->pending_send_ = PendingSend::NONE;
      this->release_pending_ = true;
      return;
    }
#endif
    this->grant_callback_.call(this->grant_id_);
  }
  if (this->state_ == State::STATE_OWNED &&
      (this->release_pending_ || now - this->granted_at_ >= this->lease_duration_ms_ - RELEASE_MARGIN_MS) &&
      this->can_send_()) {
    this->send_(this->grant_source_, 0x0600, 0, 0);
#ifdef USE_VBUS_CS_PLUS
    ++this->release_count_;
    this->last_release_duration_ = now - this->granted_at_;
#endif
    this->stop_();
    this->release_echo_expected_ = true;
  }
}

}  // namespace esphome::vbus
#endif
