#include "sx126x_radio.h"
#include "esphome/core/log.h"
#include <cmath>
#include <utility>

namespace esphome::sx126x {

// No ESP_LOG calls in this file: log listeners are user code, see sx126x_radio.h.

static constexpr uint32_t RESET_DELAY_HIGH_US = 5000;
static constexpr uint32_t RESET_DELAY_LOW_US = 2000;
static constexpr uint32_t RECEIVE_RETRY_INTERVAL_MS = 200;
// Not a chip flag: in pending_irq_, a CC1101 packet found complete by its length byte, which the chip has no buffer
// status for
static constexpr uint16_t PENDING_BY_LENGTH = 0x8000;

RadioEffects SX126xRadio::comm_report(bool ok) {
  RadioEffects effects;
  effects.report = true;
  effects.warning = ok ? nullptr : LOG_STR("Wait busy timeout");
  return effects;
}

RadioEffects SX126xRadio::configure(const RadioProfile &requested, std::span<char, 16> version) {
  ESPHOME_DEBUG_ASSERT(this->can_configure());
  this->busy_ = true;
  this->rx_retry_pending_ = false;
  this->arriving_ = false;
  this->pending_irq_ = 0;
  RadioEffects effects;
  effects.report = true;
  effects.warning = this->apply_configuration_(requested, version);
  this->commit_(effects.warning == nullptr ? RadioState::RADIO_STATE_IDLE
                                           : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
  return effects;
}

const LogString *SX126xRadio::apply_configuration_(const RadioProfile &requested, std::span<char, 16> version) {
  if (!requested.sync_valid) {
    return LOG_STR("Invalid sync value");
  }
  this->rst_pin_->digital_write(true);
  delayMicroseconds(RESET_DELAY_HIGH_US);
  pulse_pin(this->rst_pin_, false, RESET_DELAY_LOW_US);
  delayMicroseconds(RESET_DELAY_HIGH_US);
  this->bus().begin();
  AppliedProfile applied;
  switch (this->commands_.configure(requested, version, applied)) {
    case ConfigurationResult::CONFIGURATION_RESULT_OK:
      this->applied_ = applied;
      return nullptr;
    case ConfigurationResult::CONFIGURATION_RESULT_UNSUPPORTED:
      return LOG_STR("Unsupported chip version");
    default:
      return LOG_STR("Wait busy timeout");
  }
}

RadioEffects SX126xRadio::retune(uint32_t frequency) {
  ESPHOME_DEBUG_ASSERT(this->can_change_mode());
  this->busy_ = true;
  this->bus().begin();
  this->commands_.standby(STDBY_XOSC);
  // A complete CC1101 packet is held, as receiving again would overwrite it. It may have no RX_DONE yet, so it is found
  // before its sync word flag and arriving_ are cleared.
  const bool cc1101_hold = this->applied_.uses_cc1101_framing() && this->packet_waiting_();
  this->arriving_ = false;
  // A packet begun on the old frequency is abandoned, and its header or sync word flag would keep is_receiving() true.
  // A packet already received stays flagged for loop().
  this->commands_.clear_irqs(IRQ_HEADER_VALID | IRQ_SYNCWORD_VALID);
  this->commands_.set_frequency(frequency);
  // A radio that sleeps keeps a received packet in standby, held, so that reading it puts the radio back to sleep
  const bool hold = cc1101_hold || (!this->applied_.rx_start && this->packet_waiting_());
  // A held packet is read by loop(), which then receives on the new frequency
  if (this->applied_.rx_start && !hold) {
    this->receive_any_length_();
  } else if (!hold) {
    // A CRC error or timeout left flagged would keep DIO1 high, and reading it would wake the radio
    this->commands_.clear_irqs();
    this->pending_irq_ = 0;
    this->commands_.sleep();
  }
  const bool ok = this->bus().ok();
  if (ok) {
    this->applied_.frequency = frequency;
  }
  this->commit_(!ok    ? RadioState::RADIO_STATE_NEEDS_CONFIGURATION
                : hold ? RadioState::RADIO_STATE_HOLDING_RX
                       : RadioState::RADIO_STATE_IDLE);
  return comm_report(ok);
}

// 0 until the first byte is in, or when it is no CC1101 length
size_t SX126xRadio::cc1101_raw_size_(uint8_t received) {
  return received == 0 ? 0 : cc1101_raw_size(this->commands_.read_first_byte());
}

bool SX126xRadio::packet_waiting_() {
  const uint16_t irq = this->commands_.read_irq() | this->pending_irq_;
  if (irq & IRQ_RX_DONE) {
    return !(irq & IRQ_CRC_ERROR);
  }
  // The chip goes on for the longest CC1101 packet, so a shorter one can be complete before RX_DONE
  // After a failed length write, arriving_ is the only record of the packet
  if (!this->applied_.uses_cc1101_framing() || ((irq & IRQ_SYNCWORD_VALID) == 0 && !this->arriving_)) {
    return false;
  }
  const uint8_t received = this->commands_.received_bytes();
  const size_t length = this->cc1101_raw_size_(received);
  if (length == 0 || received < length) {
    return false;
  }
  this->pending_irq_ |= IRQ_RX_DONE | PENDING_BY_LENGTH;
  return true;
}

RadioEffects SX126xRadio::change_mode(ModeCommand command, uint8_t arg) {
  ESPHOME_DEBUG_ASSERT(this->can_change_mode());
  this->busy_ = true;
  this->arriving_ = false;
  this->bus().begin();
  switch (command) {
    case ModeCommand::MODE_COMMAND_RX:
      if (this->applied_.uses_cc1101_framing()) {
        // Packet parameters are not set during RX, and a packet that was arriving is abandoned
        this->commands_.standby(STDBY_XOSC);
        this->commands_.clear_irqs(IRQ_SYNCWORD_VALID);
      }
      this->receive_any_length_();
      break;
    case ModeCommand::MODE_COMMAND_TX:
      this->commands_.transmit();
      break;
    case ModeCommand::MODE_COMMAND_STANDBY:
      this->commands_.standby(static_cast<SX126xStandbyMode>(arg));
      break;
    case ModeCommand::MODE_COMMAND_SLEEP:
    case ModeCommand::MODE_COMMAND_COLD_SLEEP:
      this->commands_.sleep(command == ModeCommand::MODE_COMMAND_COLD_SLEEP);
      break;
    case ModeCommand::MODE_COMMAND_IMAGE_CAL:
      this->commands_.calibrate_image(this->applied_.frequency);
      break;
  }
  const bool ok = this->bus().ok();
  // Cold sleep loses the configuration, and a failed command leaves the chip state unknown.
  this->commit_(ok && command != ModeCommand::MODE_COMMAND_COLD_SLEEP ? RadioState::RADIO_STATE_IDLE
                                                                      : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
  return comm_report(ok);
}

RadioEffects SX126xRadio::start_transmit(SX126xTransmitListener *listener, const uint8_t *data, size_t len,
                                         uint32_t timeout_ms) {
  RadioEffects effects;
  if (this->state_ == RadioState::RADIO_STATE_NEEDS_CONFIGURATION) {
    effects.result = SX126xError::SX126X_ERROR_NOT_READY;
    return effects;
  }
  if (this->busy_ || this->state_ != RadioState::RADIO_STATE_IDLE) {
    effects.result = SX126xError::SX126X_ERROR_BUSY;
    return effects;
  }
  const uint8_t fixed_length = this->applied_.payload_length;
  if (data == nullptr || len == 0 || len > this->max_packet_size() || (fixed_length != 0 && len != fixed_length)) {
    effects.result = SX126xError::SX126X_ERROR_INVALID_PARAMS;
    return effects;
  }
  this->busy_ = true;
  this->bus().begin();
  this->commands_.standby(STDBY_XOSC);
  // RX cannot advance in standby. Keep a packet that completed before standby intact for
  // poll(), before clearing IRQs or overwriting the shared FIFO. A failed read returns 0.
  // A packet that failed its CRC is not delivered, so it does not hold up the send. The CRC of a CC1101 packet is only
  // checked when it is read, so noise can hold up one send.
  if (this->packet_waiting_()) {
    this->commit_(RadioState::RADIO_STATE_HOLDING_RX);
    effects.result = SX126xError::SX126X_ERROR_BUSY;
    return effects;
  }
  this->commands_.clear_irqs();
  this->pending_irq_ = 0;
  uint8_t raw[CC1101_RAW_SIZE];
  if (this->applied_.uses_cc1101_framing()) {
    len = cc1101_encode({data, len}, raw);
    data = raw;
  }
  if (fixed_length == 0) {
    this->commands_.set_packet_length(this->applied_, len);
  }
  this->commands_.write_fifo(data, len);
  this->commands_.transmit(timeout_ms);
  if (!this->bus().ok()) {
    const bool restored = this->restore_(this->applied_.rx_start);
    this->commit_(restored ? RadioState::RADIO_STATE_IDLE : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
    effects = comm_report(restored);
    effects.result = SX126xError::SX126X_ERROR_BUSY_TIMEOUT;
    return effects;
  }
  this->tx_ = {listener, millis(), timeout_ms};
  this->commit_(RadioState::RADIO_STATE_TRANSMITTING);
  // No status report on success, so no user code runs before the caller has the result.
  // The completion reports status instead.
  return effects;
}

RadioEffects SX126xRadio::poll_transmit(uint32_t now) {
  if (this->busy_ || !this->is_transmitting()) {
    return {};
  }
  bool done = false;
  SX126xError outcome = SX126xError::SX126X_ERROR_NONE;
  if (this->dio1_pin_->digital_read()) {
    this->busy_ = true;
    this->bus().begin();
    const uint16_t status = this->commands_.read_irq();
    this->commands_.clear_irqs(status);
    this->busy_ = false;
    if (!this->bus().ok()) {
      outcome = SX126xError::SX126X_ERROR_BUSY_TIMEOUT;
      done = true;
    } else if (status & IRQ_RX_TX_TIMEOUT) {
      outcome = SX126xError::SX126X_ERROR_TIMEOUT;
      done = true;
    } else if (status & IRQ_TX_DONE) {
      done = true;
    }
  }
  // A cached loop tick can precede admission; signed subtraction also handles wraparound.
  if (!done && static_cast<int32_t>(now - this->tx_.started_ms) >= static_cast<int32_t>(this->tx_.timeout_ms)) {
    outcome = SX126xError::SX126X_ERROR_TIMEOUT;
    done = true;
  }
  return done ? this->finish_transmit_(outcome) : RadioEffects{};
}

RadioEffects SX126xRadio::cancel_transmit(SX126xTransmitListener *listener) {
  if (this->busy_ || !this->is_transmitting() || listener == nullptr || listener != this->tx_.listener) {
    return {};
  }
  return this->finish_transmit_(SX126xError::SX126X_ERROR_CANCELLED);
}

// The only place a send ends.
RadioEffects SX126xRadio::finish_transmit_(SX126xError result) {
  this->busy_ = true;
  const bool restored = this->restore_(this->applied_.rx_start);
  this->commit_(restored ? RadioState::RADIO_STATE_IDLE : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
  RadioEffects effects = comm_report(restored);
  effects.result = restored ? result : SX126xError::SX126X_ERROR_BUSY_TIMEOUT;
  effects.listener = std::exchange(this->tx_.listener, nullptr);
  effects.finished = true;
  return effects;
}

bool SX126xRadio::restore_(bool listen) {
  this->arriving_ = false;
  this->bus().begin();
  this->commands_.standby(STDBY_XOSC);
  this->commands_.clear_irqs();
  if (this->applied_.payload_length == 0) {
    this->commands_.set_packet_length(this->applied_, this->applied_.receive_length());
  }
  if (listen) {
    this->commands_.receive(this->applied_.uses_cc1101_framing());
  } else {
    this->commands_.sleep();
  }
  return this->bus().ok();
}

bool SX126xRadio::is_receiving() {
  if (this->state_ == RadioState::RADIO_STATE_HOLDING_RX) {
    return true;
  }
  // A radio that sleeps after sending is not listening, and reading it would wake it
  if (this->busy_ || this->state_ != RadioState::RADIO_STATE_IDLE || !this->applied_.rx_start) {
    return false;
  }
  // DIO1 signals a received packet that loop() has not read yet
  if (this->arriving_ || this->pending_irq_ != 0 || this->dio1_pin_->digital_read()) {
    return true;
  }
  this->busy_ = true;
  this->bus().begin();
  const uint16_t status = this->commands_.read_irq();
  this->busy_ = false;
  // A failed read counts as receiving, so the link holds the send and warns if the radio stays unreadable
  return !this->bus().ok() || (status & (IRQ_HEADER_VALID | IRQ_SYNCWORD_VALID)) != 0;
}

float SX126xRadio::read_rssi_instant(uint32_t now) {
  // Reading a radio that sleeps would wake it. DIO1 signals a received packet that loop() has not read yet.
  if (this->busy_ || this->state_ != RadioState::RADIO_STATE_IDLE || !this->commands_.receiving() || this->arriving_ ||
      this->pending_irq_ != 0 || this->dio1_pin_->digital_read()) {
    return NAN;
  }
  this->busy_ = true;
  this->bus().begin();
  const uint16_t status = this->commands_.read_irq();
  float rssi = NAN;
  if ((status & IRQ_PREAMBLE_DETECTED) == 0) {
    this->preamble_seen_ = false;
  } else if (!this->preamble_seen_) {
    this->preamble_seen_ = true;
    this->preamble_seen_ms_ = now;
  } else if ((status & (IRQ_HEADER_VALID | IRQ_SYNCWORD_VALID)) == 0 &&
             now - this->preamble_seen_ms_ >= this->applied_.preamble_hold_ms) {
    // The flag stays set when no packet follows: a lone preamble, or noise taken as one
    this->commands_.clear_irqs(IRQ_PREAMBLE_DETECTED);
    this->preamble_seen_ = false;
  }
  if ((status & (IRQ_PREAMBLE_DETECTED | IRQ_HEADER_VALID | IRQ_SYNCWORD_VALID)) == 0) {
    rssi = this->commands_.read_rssi_instant();
  }
  this->busy_ = false;
  return this->bus().ok() ? rssi : NAN;
}

RadioEffects SX126xRadio::poll(uint32_t now, std::span<uint8_t, SX126X_MAX_PACKET_SIZE> packet) {
  if (this->busy_) {
    return {};
  }
  if (this->is_transmitting()) {
    return this->poll_transmit(now);
  }
  RadioEffects effects;
  if (this->state_ == RadioState::RADIO_STATE_NEEDS_CONFIGURATION) {
    effects.sleep_loop = true;  // Polling cannot recover the radio; configure() can.
    return effects;
  }
  if (this->rx_retry_pending_ && now - this->rx_retry_started_ms_ < RECEIVE_RETRY_INTERVAL_MS) {
    return effects;
  }
  const bool holding = this->state_ == RadioState::RADIO_STATE_HOLDING_RX;
  if (!holding && this->pending_irq_ == 0 && !this->dio1_pin_->digital_read()) {
    effects.sleep_loop = this->dio1_pin_->is_internal();  // Its interrupt wakes the loop.
    return effects;
  }
  if (this->pending_irq_ == 0 && this->applied_.uses_cc1101_framing() && this->commands_.receiving() &&
      this->read_packet_start_(now)) {
    return comm_report(this->bus().ok());
  }
  return this->receive_(holding, now, packet);
}

void SX126xRadio::receive_any_length_() {
  if (this->applied_.uses_cc1101_framing())
    this->commands_.set_packet_length(this->applied_, this->applied_.receive_length());
  this->commands_.receive(this->applied_.uses_cc1101_framing());
}

// The chip cannot read the length of a CC1101 packet and would go on for the longest one, deaf to the reply that
// follows a short packet. So this waits for the length, as such a packet can end before the next loop.
bool SX126xRadio::read_packet_start_(uint32_t now) {
  this->busy_ = true;
  this->bus().begin();
  const uint16_t status = this->commands_.read_irq();
  if (this->bus().ok() &&
      ((status & IRQ_SYNCWORD_VALID) == 0 || (status & (IRQ_RX_DONE | IRQ_RX_TX_TIMEOUT | IRQ_CRC_ERROR)) != 0)) {
    this->busy_ = false;
    return false;
  }
  this->commands_.clear_irqs(IRQ_SYNCWORD_VALID);
  const uint32_t start = micros();
  bool in_time;
  uint8_t received;
  do {
    // Checked before the read, as another task may run in between for longer than that
    in_time = micros() - start < this->applied_.first_byte_wait_us;
    received = this->commands_.received_bytes();
  } while (received == 0 && in_time && this->bus().ok());
  const size_t length = this->cc1101_raw_size_(received);
  if (length == 0 && this->bus().ok()) {
    // Noise
    this->commit_(this->restore_(true) ? RadioState::RADIO_STATE_IDLE : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
    return true;
  }
  if (received < length) {
    this->commands_.set_receiving_length(length);
    received = this->commands_.received_bytes();
  }
  const bool ok = this->bus().ok();
  // If the last byte arrived before the new length was set, the chip goes on, but the packet is complete
  if (ok && received >= length) {
    this->pending_irq_ = IRQ_RX_DONE | PENDING_BY_LENGTH;
    this->busy_ = false;
    return false;
  }
  // After a bus failure the packet still arrives, at worst with the full length
  this->arriving_ = true;
  this->rx_retry_pending_ = !ok;
  this->rx_retry_started_ms_ = now;
  this->commit_(RadioState::RADIO_STATE_IDLE);
  return true;
}

RadioEffects SX126xRadio::receive_(bool holding, uint32_t now, std::span<uint8_t, SX126X_MAX_PACKET_SIZE> packet) {
  this->busy_ = true;
  this->bus().begin();
  // A packet whose read failed has had its flags cleared, so they are kept until it is read.
  const uint16_t irq = this->commands_.read_irq();
  const uint16_t status = irq | this->pending_irq_;
  bool received = (status & IRQ_RX_DONE) && !(status & IRQ_CRC_ERROR);
  if (!holding) {
    // Cleared before the read, so a packet that completes during the read raises DIO1 again.
    // A held packet keeps its IRQ until restoration.
    this->commands_.clear_irqs(status & ~PENDING_BY_LENGTH);
  }
  float rssi = 0, snr = 0;
  uint8_t length = 0;
  if (received) {
    // A retry keeps the chip's buffer status: the chip's flag was cleared before the failed read
    const bool ended_by_chip = (irq & IRQ_RX_DONE) != 0 || (status & PENDING_BY_LENGTH) == 0;
    this->commands_.read_packet(this->applied_, ended_by_chip, packet, length, rssi, snr);
  }
  const bool read = this->bus().ok();
  if (read && received && this->applied_.uses_cc1101_framing()) {
    length = cc1101_decode(packet.first(length));
    received = length != 0;
  }
  this->pending_irq_ = read ? 0 : status;
  // Do not spend a BUSY timeout on every loop while a read keeps failing.
  this->rx_retry_pending_ = !read;
  this->rx_retry_started_ms_ = now;
  RadioState next = this->state_;
  // The next CC1101 packet needs the full length again, and has to start at the start of the FIFO
  const bool listen = this->applied_.uses_cc1101_framing() && this->commands_.receiving();
  if (read && (holding || listen)) {
    next = this->restore_(listen || this->applied_.rx_start) ? RadioState::RADIO_STATE_IDLE
                                                             : RadioState::RADIO_STATE_NEEDS_CONFIGURATION;
  }
  this->commit_(next);
  RadioEffects effects = comm_report(read && next != RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
  effects.received = read && received;
  effects.rssi = rssi;
  effects.snr = snr;
  effects.packet_length = length;
  return effects;
}

}  // namespace esphome::sx126x
