#include "lr2021_radio.h"
#include "esphome/core/log.h"
#include <cmath>
#include <utility>

namespace esphome::lr2021 {

// No ESP_LOG calls in this file: log listeners are user code, see lr2021_radio.h.

static constexpr uint32_t RESET_PULSE_MS = 10;
// The chip boots for about 273 ms after a reset, with BUSY high
static constexpr uint32_t RESET_BOOT_MS = 300;
static constexpr uint32_t RESET_TIMEOUT_MS = 3000;
static constexpr uint32_t RECEIVE_RETRY_INTERVAL_MS = 200;
// Flags of a packet that ended without a valid payload; its bytes stay in the FIFO
static constexpr uint32_t IRQ_RX_FAILED = IRQ_CRC_ERROR | IRQ_LEN_ERROR | IRQ_LORA_HEADER_ERROR;

static const LogString *configuration_warning(ConfigurationResult result) {
  switch (result) {
    case ConfigurationResult::CONFIGURATION_RESULT_OK:
      return nullptr;
    case ConfigurationResult::CONFIGURATION_RESULT_BUSY_TIMEOUT:
      return LOG_STR("Wait busy timeout");
    case ConfigurationResult::CONFIGURATION_RESULT_UNSUPPORTED:
      return LOG_STR("No LR2021 found");
    case ConfigurationResult::CONFIGURATION_RESULT_CALIBRATION_FAILED:
      return LOG_STR("Calibration failed");
    case ConfigurationResult::CONFIGURATION_RESULT_TCXO_FAILED:
      return LOG_STR("TCXO did not start; try a longer tcxo_delay");
    case ConfigurationResult::CONFIGURATION_RESULT_COMMAND_FAILED:
      return LOG_STR("The radio rejected a command");
  }
  return nullptr;
}

RadioEffects LR2021Radio::comm_report(bool ok, const LogString *failure) {
  RadioEffects effects;
  effects.report = true;
  effects.warning = ok ? nullptr : failure;
  return effects;
}

RadioEffects LR2021Radio::comm_report(bool ok) { return comm_report(ok, LOG_STR("Wait busy timeout")); }

const LogString *LR2021Radio::failure_(bool rejected) {
  if (!this->bus().ok()) {
    return LOG_STR("Wait busy timeout");
  }
  if (rejected) {
    return configuration_warning(ConfigurationResult::CONFIGURATION_RESULT_COMMAND_FAILED);
  }
  return configuration_warning((this->commands_.calibration_errors() & ERROR_HF_XOSC_START)
                                   ? ConfigurationResult::CONFIGURATION_RESULT_TCXO_FAILED
                                   : ConfigurationResult::CONFIGURATION_RESULT_CALIBRATION_FAILED);
}

RadioEffects LR2021Radio::configure(const RadioProfile &requested, std::span<char, 16> version) {
  ESPHOME_DEBUG_ASSERT(this->can_configure());
  this->busy_ = true;
  this->rx_retry_pending_ = false;
  this->pending_irq_ = 0;
  RadioEffects effects;
  effects.report = true;
  effects.warning = this->apply_configuration_(requested, version);
  this->commit_(effects.warning == nullptr ? RadioState::RADIO_STATE_IDLE
                                           : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
  return effects;
}

const LogString *LR2021Radio::apply_configuration_(const RadioProfile &requested, std::span<char, 16> version) {
  // The LoRa sync word is one byte, or two in the SX126x register form
  if (!requested.sync_valid || (requested.modulation == PACKET_TYPE_LORA && requested.sync_size > 2)) {
    return LOG_STR("Invalid sync value");
  }
  if ((requested.modulation == PACKET_TYPE_LORA) != (requested.bandwidth < LR2021_BW_FIRST_FSK)) {
    return LOG_STR("Bandwidth does not suit the modulation");
  }
  if (this->state_ == RadioState::RADIO_STATE_NEEDS_CONFIGURATION || !this->applied_.same_startup(requested)) {
    pulse_reset(this->rst_pin_, {.low_ms = RESET_PULSE_MS, .high_after_ms = RESET_BOOT_MS});
    this->bus().begin();
    this->bus().wait_ready(RESET_TIMEOUT_MS);
    this->calibrated_frequency_ = 0;
    const LogString *warning = configuration_warning(this->commands_.start(requested, version));
    if (warning != nullptr) {
      return warning;
    }
  } else {
    this->bus().begin();
  }
  AppliedProfile applied;
  const LogString *warning =
      configuration_warning(this->commands_.configure(requested, applied, this->calibrated_frequency_));
  if (warning == nullptr) {
    this->applied_ = applied;
  }
  return warning;
}

void LR2021Radio::resume_() {
  if (this->applied_.rx_start) {
    this->listen_();
  } else {
    this->commands_.sleep();
  }
}

void LR2021Radio::listen_() {
  // A packet cut off by standby leaves its bytes in the FIFO, ahead of the next one, and its sync word or header flag
  // would keep is_receiving() true. A packet already received stays flagged for loop().
  this->commands_.clear_irqs(IRQ_PREAMBLE_DETECTED | IRQ_SYNC_HEADER_VALID);
  this->preamble_seen_ = false;
  if (this->packet_waiting_()) {
    // A second packet would follow it in the FIFO, so RX starts again once it is read
    this->commands_.await_read();
    return;
  }
  this->commands_.clear_rx_fifo();
  this->commands_.receive(this->applied_);
}

RadioEffects LR2021Radio::retune(uint32_t frequency) {
  ESPHOME_DEBUG_ASSERT(this->can_change_mode());
  this->busy_ = true;
  this->bus().begin();
  this->commands_.clear_irqs(IRQ_CMD_ERROR);
  this->commands_.standby(this->applied_.standby);
  const uint32_t calibrated = this->calibrated_frequency_;
  const uint32_t offset = frequency > calibrated ? frequency - calibrated : calibrated - frequency;
  bool calibrated_ok = true;
  if (offset >= LR2021Commands::CALIBRATION_SPAN) {
    calibrated_ok = this->commands_.calibrate_front_end(frequency);
    if (calibrated_ok) {
      this->calibrated_frequency_ = frequency;
    }
  }
  this->commands_.set_frequency(frequency);
  // Receiving sets the frequency again, from the applied profile
  this->applied_.frequency = frequency;
  // Read before sleep: reading a sleeping radio would wake it
  bool rejected = !this->applied_.rx_start && this->rejected_();
  // A radio that sleeps keeps a received packet in standby, held, so that reading it puts the radio back to sleep
  const bool hold = !this->applied_.rx_start && this->packet_waiting_();
  if (this->applied_.rx_start) {
    this->listen_();
    rejected = this->rejected_();
  } else if (!hold) {
    // An error left flagged would keep the interrupt pin high, and reading it would wake the radio
    this->commands_.clear_irqs();
    this->pending_irq_ = 0;
    this->commands_.sleep();
  }
  const bool ok = this->bus().ok() && calibrated_ok && !rejected;
  this->commit_(!ok    ? RadioState::RADIO_STATE_NEEDS_CONFIGURATION
                : hold ? RadioState::RADIO_STATE_HOLDING_RX
                       : RadioState::RADIO_STATE_IDLE);
  return comm_report(ok, this->failure_(rejected));
}

bool LR2021Radio::rejected_() { return (this->commands_.read_irq() & IRQ_CMD_ERROR) != 0; }

bool LR2021Radio::packet_waiting_() {
  const uint32_t irq = this->commands_.read_irq() | this->pending_irq_;
  return (irq & IRQ_RX_DONE) && !(irq & IRQ_RX_FAILED);
}

RadioEffects LR2021Radio::change_mode(ModeCommand command, uint8_t arg) {
  ESPHOME_DEBUG_ASSERT(this->can_change_mode());
  this->busy_ = true;
  this->bus().begin();
  const bool sleep = command == ModeCommand::MODE_COMMAND_SLEEP || command == ModeCommand::MODE_COMMAND_COLD_SLEEP;
  // A sleeping radio cannot report a rejected command without being woken
  if (!sleep) {
    this->commands_.clear_irqs(IRQ_CMD_ERROR);
  }
  bool calibrated = true;
  bool rejected = false;
  switch (command) {
    case ModeCommand::MODE_COMMAND_RX:
      this->commands_.standby(this->applied_.standby);
      this->listen_();
      rejected = this->rejected_();
      break;
    case ModeCommand::MODE_COMMAND_TX:
      this->commands_.transmit(this->applied_);
      rejected = this->rejected_();
      break;
    case ModeCommand::MODE_COMMAND_STANDBY:
      this->commands_.standby(arg);
      rejected = this->rejected_();
      break;
    case ModeCommand::MODE_COMMAND_SLEEP:
    case ModeCommand::MODE_COMMAND_COLD_SLEEP:
      this->commands_.sleep(command == ModeCommand::MODE_COMMAND_COLD_SLEEP);
      break;
    case ModeCommand::MODE_COMMAND_IMAGE_CAL:
      this->commands_.standby(this->applied_.standby);
      calibrated = this->commands_.calibrate_front_end(this->applied_.frequency);
      this->calibrated_frequency_ = calibrated ? this->applied_.frequency : 0;
      rejected = this->rejected_();
      this->resume_();
      break;
  }
  const bool ok = this->bus().ok() && calibrated && !rejected;
  // Cold sleep loses the configuration, and a failed command leaves the chip state unknown.
  this->commit_(ok && command != ModeCommand::MODE_COMMAND_COLD_SLEEP ? RadioState::RADIO_STATE_IDLE
                                                                      : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
  return comm_report(ok, this->failure_(rejected));
}

RadioEffects LR2021Radio::start_transmit(LR2021TransmitListener *listener, const uint8_t *data, size_t len,
                                         uint32_t timeout_ms) {
  RadioEffects effects;
  if (this->state_ == RadioState::RADIO_STATE_NEEDS_CONFIGURATION) {
    effects.result = LR2021Error::LR2021_ERROR_NOT_READY;
    return effects;
  }
  if (this->busy_ || this->state_ != RadioState::RADIO_STATE_IDLE) {
    effects.result = LR2021Error::LR2021_ERROR_BUSY;
    return effects;
  }
  const uint8_t fixed_length = this->applied_.payload_length;
  if (data == nullptr || len == 0 || len > this->max_packet_size() || (fixed_length != 0 && len != fixed_length)) {
    effects.result = LR2021Error::LR2021_ERROR_INVALID_PARAMS;
    return effects;
  }
  this->busy_ = true;
  this->bus().begin();
  this->commands_.standby(this->applied_.standby);
  // RX cannot advance in standby. Keep a packet that completed before standby intact for
  // poll(), before clearing IRQs. A failed read returns 0. A packet that failed its checks is
  // not delivered, so it does not hold up the send.
  if (this->packet_waiting_()) {
    this->commit_(RadioState::RADIO_STATE_HOLDING_RX);
    effects.result = LR2021Error::LR2021_ERROR_BUSY;
    return effects;
  }
  this->commands_.clear_irqs();
  this->commands_.clear_rx_fifo();
  this->pending_irq_ = 0;
  if (fixed_length == 0) {
    this->commands_.set_packet_length(this->applied_, len);
  }
  this->commands_.write_fifo(data, len);
  this->commands_.transmit(this->applied_, timeout_ms);
  if (this->bus().ok() && this->rejected_()) {
    this->commit_(RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
    effects = comm_report(false, this->failure_(true));
    effects.result = LR2021Error::LR2021_ERROR_NOT_READY;
    return effects;
  }
  if (!this->bus().ok()) {
    const bool restored = this->restore_();
    this->commit_(restored ? RadioState::RADIO_STATE_IDLE : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
    effects = comm_report(restored);
    effects.result = LR2021Error::LR2021_ERROR_BUSY_TIMEOUT;
    return effects;
  }
  this->tx_ = {listener, millis(), timeout_ms};
  this->commit_(RadioState::RADIO_STATE_TRANSMITTING);
  // No status report on success, so no user code runs before the caller has the result.
  // The completion reports status instead.
  return effects;
}

RadioEffects LR2021Radio::poll_transmit(uint32_t now) {
  if (this->busy_ || !this->is_transmitting()) {
    return {};
  }
  bool done = false;
  LR2021Error outcome = LR2021Error::LR2021_ERROR_NONE;
  if (this->irq_pin_->digital_read()) {
    this->busy_ = true;
    this->bus().begin();
    const uint32_t status = this->commands_.read_irq();
    this->commands_.clear_irqs(status);
    this->busy_ = false;
    if (!this->bus().ok()) {
      outcome = LR2021Error::LR2021_ERROR_BUSY_TIMEOUT;
      done = true;
    } else if (status & IRQ_TIMEOUT) {
      outcome = LR2021Error::LR2021_ERROR_TIMEOUT;
      done = true;
    } else if (status & IRQ_TX_DONE) {
      done = true;
    }
  }
  // A cached loop tick can precede admission; signed subtraction also handles wraparound.
  if (!done && static_cast<int32_t>(now - this->tx_.started_ms) >= static_cast<int32_t>(this->tx_.timeout_ms)) {
    outcome = LR2021Error::LR2021_ERROR_TIMEOUT;
    done = true;
  }
  return done ? this->finish_transmit_(outcome) : RadioEffects{};
}

RadioEffects LR2021Radio::cancel_transmit(LR2021TransmitListener *listener) {
  if (this->busy_ || !this->is_transmitting() || listener == nullptr || listener != this->tx_.listener) {
    return {};
  }
  return this->finish_transmit_(LR2021Error::LR2021_ERROR_CANCELLED);
}

// The only place a send ends.
RadioEffects LR2021Radio::finish_transmit_(LR2021Error result) {
  this->busy_ = true;
  const bool restored = this->restore_();
  this->commit_(restored ? RadioState::RADIO_STATE_IDLE : RadioState::RADIO_STATE_NEEDS_CONFIGURATION);
  RadioEffects effects = comm_report(restored, this->failure_(true));
  // The send itself ended; only a bus failure makes its outcome unknown
  effects.result = this->bus().ok() ? result : LR2021Error::LR2021_ERROR_BUSY_TIMEOUT;
  effects.listener = std::exchange(this->tx_.listener, nullptr);
  effects.finished = true;
  return effects;
}

bool LR2021Radio::restore_() {
  this->bus().begin();
  this->commands_.standby(this->applied_.standby);
  this->commands_.clear_irqs();
  this->commands_.clear_rx_fifo();
  if (this->applied_.payload_length == 0) {
    this->commands_.set_packet_length(this->applied_, this->max_packet_size());
  }
  this->resume_();
  // The IRQs were cleared above, so a rejection is from these commands
  return this->bus().ok() && !(this->applied_.rx_start && this->rejected_());
}

bool LR2021Radio::is_receiving() {
  if (this->state_ == RadioState::RADIO_STATE_HOLDING_RX) {
    return true;
  }
  // A radio that is not in RX has no packet arriving, and reading it in sleep would wake it
  if (this->busy_ || this->state_ != RadioState::RADIO_STATE_IDLE || !this->commands_.receiving()) {
    return false;
  }
  // The interrupt pin signals a received packet that loop() has not read yet
  if (this->pending_irq_ != 0 || this->irq_pin_->digital_read()) {
    return true;
  }
  this->busy_ = true;
  this->bus().begin();
  const uint32_t status = this->commands_.read_irq();
  this->busy_ = false;
  // A failed read counts as receiving, so the link holds the send and warns if the radio stays unreadable
  return !this->bus().ok() || (status & IRQ_SYNC_HEADER_VALID) != 0;
}

float LR2021Radio::read_rssi_instant(uint32_t now) {
  // A radio that is not in RX has no channel power to report, and reading it in sleep would wake it. The interrupt pin
  // signals a received packet that loop() has not read yet.
  if (this->busy_ || this->state_ != RadioState::RADIO_STATE_IDLE || !this->commands_.receiving() ||
      this->pending_irq_ != 0 || this->irq_pin_->digital_read()) {
    return NAN;
  }
  this->busy_ = true;
  this->bus().begin();
  const uint32_t status = this->commands_.read_irq();
  float rssi = NAN;
  if ((status & IRQ_PREAMBLE_DETECTED) == 0) {
    this->preamble_seen_ = false;
  } else if (!this->preamble_seen_) {
    this->preamble_seen_ = true;
    this->preamble_seen_ms_ = now;
  } else if ((status & IRQ_SYNC_HEADER_VALID) == 0 &&
             now - this->preamble_seen_ms_ >= this->applied_.preamble_hold_ms) {
    // The flag stays set when no packet follows: a lone preamble, or noise taken as one
    this->commands_.clear_irqs(IRQ_PREAMBLE_DETECTED);
    this->preamble_seen_ = false;
  }
  if ((status & (IRQ_PREAMBLE_DETECTED | IRQ_SYNC_HEADER_VALID)) == 0) {
    rssi = this->commands_.read_rssi_instant();
  }
  this->busy_ = false;
  return this->bus().ok() ? rssi : NAN;
}

RadioEffects LR2021Radio::poll(uint32_t now, std::span<uint8_t, LR2021_MAX_PACKET_SIZE> packet) {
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
  // In sleep, DIO5's pull-up holds the pin high, and reading the flags would wake the radio
  if (!holding && this->pending_irq_ == 0 && (this->bus().asleep() || !this->irq_pin_->digital_read())) {
    effects.sleep_loop = this->irq_pin_->is_internal();  // Its interrupt wakes the loop.
    return effects;
  }
  return this->receive_(holding, now, packet);
}

RadioEffects LR2021Radio::receive_(bool holding, uint32_t now, std::span<uint8_t, LR2021_MAX_PACKET_SIZE> packet) {
  this->busy_ = true;
  this->bus().begin();
  // A packet whose read failed has had its flags cleared, so they are kept until it is read.
  const uint32_t status = this->commands_.read_irq() | this->pending_irq_;
  const bool received = (status & IRQ_RX_DONE) && !(status & IRQ_RX_FAILED);
  if (!holding) {
    // A held packet keeps its IRQ until restoration.
    this->commands_.clear_irqs(status);
    this->preamble_seen_ = false;
  }
  float rssi = 0, snr = 0;
  uint8_t length = 0;
  bool read_ok = true;
  if (received) {
    this->commands_.read_packet(this->applied_.modulation, packet, length, rssi, snr);
    // Reading takes the packet out of the FIFO, so a failure after it must not read it again
    read_ok = this->bus().ok();
  } else if (status & IRQ_RX_FAILED) {
    // A packet that failed its checks leaves its bytes in the FIFO, ahead of the next one
    this->commands_.clear_rx_fifo();
  }
  const bool read = received ? read_ok : this->bus().ok();
  this->pending_irq_ = read ? 0 : status;
  // RX stopped after the packet. A held packet is followed by restoration instead.
  bool rejected = false;
  if (read && !holding && this->commands_.receiving()) {
    // A LoRa header error leaves the radio in RX, which refuses the RX settings
    if (!(status & IRQ_RX_DONE)) {
      this->commands_.standby(this->applied_.standby);
    }
    this->listen_();
    rejected = this->rejected_();
  }
  const bool cleaned = this->bus().ok() && !rejected;
  // Do not spend a BUSY timeout on every loop while a read keeps failing.
  this->rx_retry_pending_ = !read;
  this->rx_retry_started_ms_ = now;
  RadioState next = this->state_;
  if (read && !cleaned) {
    // The FIFO may still hold bytes ahead of the next packet, or the radio refused RX
    next = RadioState::RADIO_STATE_NEEDS_CONFIGURATION;
  } else if (read && holding) {
    next = this->restore_() ? RadioState::RADIO_STATE_IDLE : RadioState::RADIO_STATE_NEEDS_CONFIGURATION;
  }
  this->commit_(next);
  RadioEffects effects =
      comm_report(cleaned && next != RadioState::RADIO_STATE_NEEDS_CONFIGURATION, this->failure_(true));
  effects.received = read && received;
  effects.rssi = rssi;
  effects.snr = snr;
  effects.packet_length = length;
  return effects;
}

}  // namespace esphome::lr2021
