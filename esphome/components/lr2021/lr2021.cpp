#include "lr2021.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <algorithm>

namespace esphome::lr2021 {

ESPHOME_LOG_TAG(TAG, "lr2021");
static constexpr uint32_t TRANSMIT_TIMEOUT_MS = 4000;
static constexpr uint32_t MAX_TRANSMIT_TIMEOUT_MS = 262143;
static constexpr uint32_t RECONFIGURE_INTERVAL_ID = 0;
static constexpr uint32_t RECONFIGURE_INTERVAL_MS = 1000;

// Indexed by LR2021Error.
PROGMEM_STRING_TABLE(LR2021ErrorStrings, "none", "timeout", "invalid payload", "radio not ready", "bus timeout",
                     "radio busy", "cancelled");

void LR2021::setup() {
  GPIOPin *irq = this->radio_.get_irq_pin();
  this->radio_.bus().get_busy_pin()->setup();
  this->radio_.get_rst_pin()->setup();
  this->radio_.get_rst_pin()->digital_write(true);
  setup_wake_interrupt(irq, this, gpio::INTERRUPT_RISING_EDGE);

  this->radio_.bus().setup();

  // A failure is reported through mark_failed() only, with its own reason
  const RadioEffects effects = this->radio_.configure(this->requested_profile_, this->version_);
  if (effects.warning != nullptr) {
    if (this->radio_.calibration_errors() != 0) {
      ESP_LOGE(TAG, "Calibration errors 0x%04X", this->radio_.calibration_errors());
    }
    this->mark_failed(effects.warning);
    return;
  }
  this->apply_(effects);
}

void LR2021::apply_(const RadioEffects &effects) {
  // User code may only run once the radio has committed. A rejection during another
  // operation's command sequence carries no status or callbacks.
  ESPHOME_DEBUG_ASSERT(!this->radio_.busy() || (!effects.report && effects.listener == nullptr && !effects.received));
  if (effects.sleep_loop) {
    this->disable_loop();
  } else if (this->radio_.state() != RadioState::RADIO_STATE_NEEDS_CONFIGURATION) {
    this->enable_loop();
  }
  this->watch_configuration_();
  // The packet buffer is borrowed from the status report until listeners return;
  // loop() will not refill it meanwhile.
  // The owner the packet was received for; the callbacks below can apply another profile
  LR2021Listener *const owner = this->profile_owner_;
  if (effects.received) {
    this->rx_dispatching_ = true;
  }
  if (effects.report) {
    this->status_comm_result(effects.warning == nullptr, effects.warning);
  }
  if (effects.listener != nullptr) {
    effects.listener->on_transmit_complete(effects.result);
  }
  if (effects.received) {
    const ByteView packet(this->packet_.data(), effects.packet_length);
    if (owner != nullptr) {
      owner->on_packet(packet, effects.rssi, effects.snr);
    } else {
      for (auto *listener : this->listeners_) {
        listener->on_packet(packet, effects.rssi, effects.snr);
      }
      this->packet_trigger_.trigger(packet, effects.rssi, effects.snr);
    }
    this->rx_dispatching_ = false;
  }
}

void LR2021::configure() {
  // Before setup() the bus is not set up, and after a failed setup the radio stays unused
  if (!this->is_ready()) {
    return;
  }
  if (!this->radio_.can_configure()) {
    ESP_LOGW(TAG, "Radio operation in progress, configuration ignored");
    return;
  }
  this->cold_sleep_ = false;
  this->apply_(this->radio_.configure(this->profile_(), this->version_));
}

bool LR2021::apply_profile(const RadioProfile *profile, LR2021Listener *owner) {
  if (!this->is_ready() || !this->radio_.can_configure()) {
    return false;
  }
  if (profile != nullptr) {
    this->alternate_profile_ = *profile;
    this->profile_owner_ = owner;
  } else {
    this->profile_owner_ = nullptr;
  }
  this->configure();
  return true;
}

// A failed command leaves the radio needing configuration, which nothing else would do, so a node
// that only uses YAML would stay deaf. Cold sleep is asked for, so it waits for a mode command.
void LR2021::watch_configuration_() {
  const bool needed = this->radio_.state() == RadioState::RADIO_STATE_NEEDS_CONFIGURATION && !this->cold_sleep_;
  if (needed == this->reconfigure_pending_) {
    return;
  }
  this->reconfigure_pending_ = needed;
  if (needed) {
    this->set_interval(RECONFIGURE_INTERVAL_ID, RECONFIGURE_INTERVAL_MS, [this]() { this->configure(); });
  } else {
    this->cancel_interval(RECONFIGURE_INTERVAL_ID);
  }
}

void LR2021::set_mode_rx() { this->change_mode_(ModeCommand::MODE_COMMAND_RX); }
void LR2021::set_mode_tx() { this->change_mode_(ModeCommand::MODE_COMMAND_TX); }
void LR2021::set_mode_standby(LR2021StandbyMode mode) { this->change_mode_(ModeCommand::MODE_COMMAND_STANDBY, mode); }
void LR2021::set_mode_sleep(bool cold) {
  this->change_mode_(cold ? ModeCommand::MODE_COMMAND_COLD_SLEEP : ModeCommand::MODE_COMMAND_SLEEP);
}
void LR2021::run_image_cal() { this->change_mode_(ModeCommand::MODE_COMMAND_IMAGE_CAL); }

void LR2021::retune(uint32_t frequency) {
  if (frequency < MIN_FREQUENCY || frequency > MAX_FREQUENCY) {
    ESP_LOGW(TAG, "Frequency %" PRIu32 " Hz out of range, ignored", frequency);
    return;
  }
  const bool configured = this->radio_.state() != RadioState::RADIO_STATE_NEEDS_CONFIGURATION;
  if (configured && !this->radio_.can_change_mode()) {
    ESP_LOGW(TAG, "Radio unavailable, frequency change ignored");
    return;
  }
  // Kept for the next configuration, which is all an unconfigured or cold-sleeping radio gets
  this->active_profile_().frequency = frequency;
  if (!configured) {
    return;
  }
  this->apply_(this->radio_.retune(frequency));
}

void LR2021::change_mode_(ModeCommand command, uint8_t arg) {
  const bool sleep = command == ModeCommand::MODE_COMMAND_SLEEP || command == ModeCommand::MODE_COMMAND_COLD_SLEEP;
  if (this->cold_sleep_) {
    if (sleep) {
      return;
    }
    // Cold sleep lost the configuration, so waking needs it applied again first
    this->configure();
  }
  if (!this->radio_.can_change_mode()) {
    ESP_LOGW(TAG, "Radio unavailable, mode change ignored");
    return;
  }
  this->cold_sleep_ = command == ModeCommand::MODE_COMMAND_COLD_SLEEP;
  this->apply_(this->radio_.change_mode(command, arg));
}

size_t LR2021::get_max_packet_size() { return this->radio_.max_packet_size(); }

LR2021Error LR2021::transmit_packet(const uint8_t *data, size_t len) {
  // Slow LoRa settings can take longer than TRANSMIT_TIMEOUT_MS for one packet
  const uint32_t timeout_ms = std::min(TRANSMIT_TIMEOUT_MS + this->radio_.max_airtime_ms(), MAX_TRANSMIT_TIMEOUT_MS);
  LR2021Error result = this->start_transmit_(nullptr, data, len, timeout_ms);
  if (result == LR2021Error::LR2021_ERROR_NONE) {
    // Wait for this send's own completion. A send without a listener cannot be cancelled,
    // and no user code runs between these polls, so the send cannot be replaced.
    result = LR2021Error::LR2021_ERROR_NOT_READY;
    while (this->radio_.is_transmitting()) {
      const RadioEffects effects = this->radio_.poll_transmit(millis());
      if (effects.finished) {
        result = effects.result;
        this->apply_(effects);
        break;
      }
      App.feed_wdt();
    }
  }
  // A send refused for a received packet still waiting to be read is not a fault
  if (result == LR2021Error::LR2021_ERROR_BUSY) {
    ESP_LOGD(TAG, "Packet send failed: %s", LOG_STR_ARG(LR2021ErrorStrings::get_log_str(result)));
  } else if (result != LR2021Error::LR2021_ERROR_NONE) {
    ESP_LOGW(TAG, "Packet send failed: %s", LOG_STR_ARG(LR2021ErrorStrings::get_log_str(result)));
  }
  return result;
}

LR2021Error LR2021::start_transmit_async(LR2021TransmitListener *listener, const uint8_t *data, size_t len,
                                         uint32_t timeout_ms) {
  if (listener == nullptr || timeout_ms == 0 || timeout_ms > MAX_TRANSMIT_TIMEOUT_MS) {
    return LR2021Error::LR2021_ERROR_INVALID_PARAMS;
  }
  return this->start_transmit_(listener, data, len, timeout_ms);
}

LR2021Error LR2021::start_transmit_(LR2021TransmitListener *listener, const uint8_t *data, size_t len,
                                    uint32_t timeout_ms) {
  if (!this->is_ready()) {
    return LR2021Error::LR2021_ERROR_NOT_READY;
  }
  const RadioEffects effects = this->radio_.start_transmit(listener, data, len, timeout_ms);
  this->apply_(effects);
  return effects.result;
}

bool LR2021::cancel_transmit_async(LR2021TransmitListener *listener) {
  const RadioEffects effects = this->radio_.cancel_transmit(listener);
  if (!effects.finished) {
    return false;
  }
  this->apply_(effects);
  return true;
}

void LR2021::loop() {
  if (this->rx_dispatching_ || this->is_failed()) {
    return;
  }
  this->apply_(this->radio_.poll(App.get_loop_component_start_time(), this->packet_));
}

float LR2021::get_rssi_instant() { return this->radio_.read_rssi_instant(App.get_loop_component_start_time()); }

void LR2021::dump_config() {
  const RadioProfile &profile = this->requested_profile_;
  ESP_LOGCONFIG(TAG, "LR2021:\n  Ready for operation: %s",
                YESNO(!this->is_failed() && this->radio_.state() == RadioState::RADIO_STATE_IDLE));
  LOG_PIN("  CS Pin: ", this->radio_.bus().get_cs_pin());
  LOG_PIN("  BUSY Pin: ", this->radio_.bus().get_busy_pin());
  LOG_PIN("  RST Pin: ", this->radio_.get_rst_pin());
  LOG_PIN("  IRQ Pin: ", this->radio_.get_irq_pin());
  ESP_LOGCONFIG(TAG,
                "  Version: %s\n"
                "  IRQ DIO: %u\n"
                "  Regulator: %s\n"
                "  Requested configuration:\n"
                "  Frequency: %" PRIu32 " Hz\n"
                "  Bandwidth: %" PRIu32 " Hz\n"
                "  PA Power: %d dBm\n"
                "  PA Ramp: %u us\n"
                "  RX Boost: %u\n"
                "  Payload Length: %u\n"
                "  CRC Enable: %s\n"
                "  Rx Start: %s",
                this->version_, profile.irq_dio,
                profile.regulator == REGULATOR_DCDC ? LOG_STR_LITERAL("DCDC") : LOG_STR_LITERAL("LDO"),
                profile.frequency, LR2021Commands::bandwidth_hz(profile.bandwidth), profile.pa_power,
                LR2021Commands::ramp_us(profile.pa_ramp), profile.rx_boost, profile.payload_length,
                TRUEFALSE(profile.crc_enable), TRUEFALSE(profile.rx_start));
  if (profile.modulation == PACKET_TYPE_GFSK) {
    ESP_LOGCONFIG(TAG,
                  "  Modulation: FSK\n"
                  "  Deviation: %" PRIu32 " Hz\n"
                  "  Shaping: 0x%02X\n"
                  "  Preamble Size: %" PRIu16 "\n"
                  "  Preamble Detect: %" PRIu16 "\n"
                  "  Bitrate: %" PRIu32 "b/s",
                  profile.deviation, profile.shaping, profile.preamble_size, profile.preamble_detect, profile.bitrate);
  } else {
    ESP_LOGCONFIG(TAG,
                  "  Modulation: LORA\n"
                  "  Spreading Factor: %u\n"
                  "  Coding Rate: 4/%u\n"
                  "  Preamble Size: %" PRIu16,
                  profile.spreading_factor, profile.coding_rate + 4, profile.preamble_size);
  }
  if (profile.sync_size != 0) {
    char hex_buf[17];  // 8 bytes max = 16 hex chars + null
    ESP_LOGCONFIG(TAG, "  Sync Value: 0x%s", format_hex_to(hex_buf, profile.sync_value.data(), profile.sync_size));
  }
}

}  // namespace esphome::lr2021
