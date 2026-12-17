#pragma once

#include "radio_profile.h"
#include "lr2021_commands.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <span>

namespace esphome::lr2021 {

enum class LR2021Error {
  LR2021_ERROR_NONE = 0,
  LR2021_ERROR_TIMEOUT,
  LR2021_ERROR_INVALID_PARAMS,
  LR2021_ERROR_NOT_READY,
  LR2021_ERROR_BUSY_TIMEOUT,
  LR2021_ERROR_BUSY,
  LR2021_ERROR_CANCELLED
};

class LR2021TransmitListener {
 public:
  virtual void on_transmit_complete(LR2021Error result) = 0;
};

// Who may use the radio between operations. This is driver state, not the chip's mode.
enum class RadioState : uint8_t {
  // Startup, cold sleep, or a failed configuration, mode command or restoration. Only
  // configure() is accepted, which resets the chip; sends return NOT_READY and the loop sleeps.
  RADIO_STATE_NEEDS_CONFIGURATION,
  // Available. The chip is receiving or sleeping, as configured, or after the TX mode command
  // sending whatever the FIFO holds. That send is not tracked.
  RADIO_STATE_IDLE,
  // A send is on air. SPI is free between polls; only polling and cancellation are accepted.
  RADIO_STATE_TRANSMITTING,
  // Standby with a received packet left in the FIFO, found when a send entered standby.
  // The send was rejected with BUSY; the next poll() delivers the packet and restores the
  // radio. configure() may discard it to recover from repeated read failures.
  RADIO_STATE_HOLDING_RX,
};

enum class ModeCommand : uint8_t {
  MODE_COMMAND_RX,
  MODE_COMMAND_TX,
  MODE_COMMAND_STANDBY,
  MODE_COMMAND_SLEEP,
  MODE_COMMAND_COLD_SLEEP,
  MODE_COMMAND_IMAGE_CAL,
};

// What a radio operation leaves for its caller to do. The radio has already committed its
// state; the caller reports status first, then calls the listener or delivers the packet.
struct RadioEffects {
  LR2021Error result{LR2021Error::LR2021_ERROR_NONE};
  // The completion to notify when finished is set; null for a blocking send.
  LR2021TransmitListener *listener{nullptr};
  // With report set: the warning to set, or null to clear it.
  const LogString *warning{nullptr};
  float rssi{0};
  float snr{0};
  // With received set: the length of the packet in the buffer.
  uint8_t packet_length{0};
  bool report{false};
  // A send ended, and result is its outcome.
  bool finished{false};
  // The packet buffer holds a packet to deliver.
  bool received{false};
  // Nothing to poll until the next interrupt pin edge or configuration.
  bool sleep_loop{false};
};

// Owns the radio state and every SPI command sequence, as SX126xRadio does for the SX126x: every
// operation does its SPI work with busy() set, commits the next state, and returns RadioEffects;
// LR2021::apply_() then reports status and calls the listeners. Do not log here: log listeners are
// user code.
//
// Each sequence starts with bus().begin(); after a BUSY timeout the rest is skipped and
// bus().ok() is false. Every send ends in finish_transmit_(), exactly once.
//
// The chip is reset only when it needs configuration, as a reset takes about 300 ms. Later
// configurations, such as another profile, go from standby.
class LR2021Radio {
 public:
  LR2021Radio() = default;
  LR2021Radio(const LR2021Radio &) = delete;
  LR2021Radio &operator=(const LR2021Radio &) = delete;
  LR2021SpiDevice &bus() { return this->commands_.bus(); }
  void set_irq_pin(GPIOPin *pin) { this->irq_pin_ = pin; }
  void set_rst_pin(GPIOPin *pin) { this->rst_pin_ = pin; }
  GPIOPin *get_irq_pin() const { return this->irq_pin_; }
  GPIOPin *get_rst_pin() const { return this->rst_pin_; }
  RadioState state() const { return this->state_; }
  bool busy() const { return this->busy_; }
  uint16_t calibration_errors() const { return this->commands_.calibration_errors(); }
  bool is_transmitting() const { return this->state_ == RadioState::RADIO_STATE_TRANSMITTING; }
  // A held packet may be discarded: explicit reconfiguration is the recovery path.
  bool can_configure() const { return !this->busy_ && !this->is_transmitting(); }
  bool can_change_mode() const { return !this->busy_ && this->state_ == RadioState::RADIO_STATE_IDLE; }
  size_t max_packet_size() const { return this->applied_.max_packet_size(); }
  uint32_t max_airtime_ms() const { return this->applied_.max_airtime_ms; }
  // True while a packet is being received, or has been received and not yet read, so a send would lose it.
  // Reads the chip only when the radio is idle and listening; any other state reports false, a failed read true.
  bool is_receiving();
  // The power on the channel, in dBm, while the radio listens with no packet arriving: the noise floor. NAN at any
  // other time, or if the read fails.
  float read_rssi_instant(uint32_t now);

  // Requires can_configure(). Applies the requested profile, resetting the chip first if it needs configuration.
  RadioEffects configure(const RadioProfile &requested, std::span<char, 16> version);
  // Requires can_change_mode(). Moves to another frequency, calibrating the front end if it is far from the
  // frequency calibrated for, then receives or sleeps as the applied profile says.
  RadioEffects retune(uint32_t frequency);
  // Requires can_change_mode(). Cold sleep and failed commands need configuration afterwards.
  RadioEffects change_mode(ModeCommand command, uint8_t arg);
  uint8_t modulation() const { return this->applied_.modulation; }
  // Result LR2021_ERROR_NONE starts a send that finishes exactly once, through poll_transmit() or
  // cancel_transmit(). Any other result owes no completion.
  RadioEffects start_transmit(LR2021TransmitListener *listener, const uint8_t *data, size_t len, uint32_t timeout_ms);
  // Sets finished only when it ended the current send.
  RadioEffects poll_transmit(uint32_t now);
  // Sets finished only if listener owns the current send.
  RadioEffects cancel_transmit(LR2021TransmitListener *listener);
  // One loop step: polls a send, or reads a received packet into packet.
  RadioEffects poll(uint32_t now, std::span<uint8_t, LR2021_MAX_PACKET_SIZE> packet);

 private:
  struct TxOperation {
    LR2021TransmitListener *listener{nullptr};
    uint32_t started_ms{0};
    uint32_t timeout_ms{0};
  };
  void commit_(RadioState state) {
    this->state_ = state;
    this->busy_ = false;
  }
  static RadioEffects comm_report(bool ok, const LogString *failure);
  static RadioEffects comm_report(bool ok);
  // Why a sequence failed: the bus, a rejected command, or else a calibration
  const LogString *failure_(bool rejected);
  // The chip flagged a command it rejected since the flag was cleared
  bool rejected_();
  const LogString *apply_configuration_(const RadioProfile &requested, std::span<char, 16> version);
  // Receives or sleeps as the applied profile says
  void resume_();
  // Puts the radio in RX from standby
  void listen_();
  bool restore_();
  // A received packet that passed its checks is in the FIFO
  bool packet_waiting_();
  RadioEffects finish_transmit_(LR2021Error result);
  RadioEffects receive_(bool holding, uint32_t now, std::span<uint8_t, LR2021_MAX_PACKET_SIZE> packet);
  LR2021Commands commands_;
  AppliedProfile applied_;
  TxOperation tx_;
  uint32_t calibrated_frequency_{0};
  uint32_t rx_retry_started_ms_{0};
  uint32_t pending_irq_{0};       // flags of a received packet whose read failed after they were cleared
  uint32_t preamble_seen_ms_{0};  // when read_rssi_instant() first saw the current preamble flag
  GPIOPin *irq_pin_{nullptr};
  GPIOPin *rst_pin_{nullptr};
  RadioState state_{RadioState::RADIO_STATE_NEEDS_CONFIGURATION};
  bool busy_{false};
  bool rx_retry_pending_{false};
  bool preamble_seen_{false};
};

}  // namespace esphome::lr2021
