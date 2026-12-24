#include "sx127x.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace esphome::sx127x {

ESPHOME_LOG_TAG(TAG, "sx127x");
static const uint32_t FXOSC = 32000000u;
static constexpr uint32_t TRANSMIT_TIMEOUT_MS = 4000;
static constexpr uint32_t MAX_TRANSMIT_TIMEOUT_MS = 262143;  // the same range as SX126x
static constexpr uint32_t MODE_TIMEOUT_MS = 20;
static constexpr uint32_t RECONFIGURE_INTERVAL_ID = 0;
static constexpr uint32_t RECONFIGURE_INTERVAL_MS = 1000;

// Indexed by SX127xError
PROGMEM_STRING_TABLE(SX127xErrorStrings, "none", "timeout", "invalid parameters", "radio not ready", "radio busy",
                     "cancelled");

static const LogString *set_mode_failure() { return LOG_STR("Set mode failure"); }
static constexpr uint16_t RAMP[16] PROGMEM = {3400, 2000, 1000, 500, 250, 125, 100, 62, 50, 40, 31, 25, 20, 15, 12, 10};
// Aligned 32 bit loads from flash are safe on ESP8266, so this table is read directly
static constexpr uint32_t BW_HZ[22] PROGMEM = {2604,   3125,   3906,   5208,   6250,   7812,  10416, 12500,
                                               15625,  20833,  25000,  31250,  41666,  50000, 62500, 83333,
                                               100000, 125000, 166666, 200000, 250000, 500000};
static constexpr uint8_t BW_LORA[22] PROGMEM = {
    BW_7_8,  BW_7_8,  BW_7_8,  BW_7_8,  BW_7_8,   BW_7_8,   BW_10_4,  BW_15_6,  BW_15_6,  BW_20_8,  BW_31_3,
    BW_31_3, BW_41_7, BW_62_5, BW_62_5, BW_125_0, BW_125_0, BW_125_0, BW_250_0, BW_250_0, BW_250_0, BW_500_0};
static constexpr uint8_t BW_FSK_OOK[22] PROGMEM = {
    RX_BW_2_6,   RX_BW_3_1,   RX_BW_3_9,   RX_BW_5_2,   RX_BW_6_3,   RX_BW_7_8,  RX_BW_10_4, RX_BW_12_5,
    RX_BW_15_6,  RX_BW_20_8,  RX_BW_25_0,  RX_BW_31_3,  RX_BW_41_7,  RX_BW_50_0, RX_BW_62_5, RX_BW_83_3,
    RX_BW_100_0, RX_BW_125_0, RX_BW_166_7, RX_BW_200_0, RX_BW_250_0, RX_BW_250_0};

static const int32_t RSSI_OFFSET_HF = 157;
static const int32_t RSSI_OFFSET_LF = 164;
static constexpr uint8_t FIFO_SIZE = 64;
static constexpr uint32_t PACKET_IDLE_TIMEOUT_MIN_MS = 5;

static float rssi_dbm(uint8_t rssi) { return -(float) rssi / 2.0f; }

void SX127xListener::on_packet(std::span<const uint8_t> packet, float rssi, float snr) {
  // Only reached by a listener that does not override the span form
  static bool warned = false;
  if (!warned) {
    warned = true;
    ESP_LOGW(TAG, "A listener does not override on_packet(std::span<const uint8_t>, float, float); the deprecated "
                  "vector form is used, removed in 2027.6.0");
  }
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  this->on_packet(std::vector<uint8_t>(packet.begin(), packet.end()), rssi, snr);
#pragma GCC diagnostic pop
}

uint8_t SX127x::read_register_(uint8_t reg) { return this->read_register(reg & 0x7F); }

void SX127x::write_register_(uint8_t reg, uint8_t value) { this->write_register(reg | 0x80, value); }

void SX127x::read_fifo_(std::span<uint8_t> packet) {
  // One transfer per byte: in a burst read above 4 MHz the radio sends some bytes with a wrong MSB
  this->enable();
  this->write_byte(REG_FIFO & 0x7F);
  for (auto &byte : packet) {
    byte = this->transfer_byte(0x00);
  }
  this->disable();
}

// Burst write: the radio moves to the next register after each byte, except for REG_FIFO
void SX127x::write_registers_(uint8_t reg, const uint8_t *data, size_t len) {
  this->write_registers(reg | 0x80, data, len);
}

void SX127x::write_register16_(uint8_t msb_reg, uint16_t value) {
  uint8_t bytes[2];
  put_be16(bytes, value);
  this->write_registers_(msb_reg, bytes, sizeof(bytes));
}

void SX127x::setup() {
  // setup reset
  this->rst_pin_->setup();

  setup_wake_interrupt(this->dio0_pin_, this, gpio::INTERRUPT_RISING_EDGE);
#ifdef USE_SX127X_LONG_PACKET
  // FifoEmpty falling edge during long packet RX; unset on a radio without long packets
  setup_wake_interrupt(this->dio1_pin_, this, gpio::INTERRUPT_FALLING_EDGE);
#endif

  // start spi
  this->spi_setup();

  // configure rf
  const LogString *reason = this->configure_radio_();
  if (reason != nullptr) {
    this->mark_failed(reason);
    return;
  }
  this->state_ = RadioState::RADIO_STATE_IDLE;
}

void SX127x::configure() {
  // Nothing to configure before setup() or after a failed setup
  if (!this->is_ready()) {
    return;
  }
  if (this->is_transmitting()) {
    ESP_LOGW(TAG, "Radio operation in progress, configuration ignored");
    return;
  }
  const LogString *reason = this->configure_radio_();
  if (reason != nullptr) {
    this->fail_(reason);
    return;
  }
  this->state_ = RadioState::RADIO_STATE_IDLE;
  if (this->reconfigure_pending_) {
    this->reconfigure_pending_ = false;
    this->cancel_interval(RECONFIGURE_INTERVAL_ID);
  }
  this->status_clear_warning();
  this->enable_loop();
}

void SX127x::fail_(const LogString *reason) {
  this->state_ = RadioState::RADIO_STATE_NEEDS_CONFIGURATION;
  // Nothing else configures the radio again
  if (!this->reconfigure_pending_) {
    this->reconfigure_pending_ = true;
    this->set_interval(RECONFIGURE_INTERVAL_ID, RECONFIGURE_INTERVAL_MS, [this]() { this->configure(); });
  }
  // Last: a log listener may call configure(), which cancels the retry
  this->status_set_warning(reason);
}

const LogString *SX127x::configure_radio_() {
  // Until this succeeds; a held packet is discarded
  this->state_ = RadioState::RADIO_STATE_NEEDS_CONFIGURATION;
  // The preamble and sync word, with a byte to spare
  const uint32_t preamble_hold_ms =
      this->modulation_ == MOD_LORA ? 0
                                    : (this->preamble_size_ + this->sync_value_.size() + 1) * 8000 / this->bitrate_ + 1;
  this->applied_ = {this->frequency_,  this->payload_length_, preamble_hold_ms,
                    this->modulation_, this->packet_mode_,    this->rx_start_};
  this->applied_.lora_500khz = this->modulation_ == MOD_LORA && this->bandwidth_ == SX127X_BW_500_0;
#ifdef USE_SX127X_LONG_PACKET
  this->applied_.payload_length_func = this->payload_length_func_;
  if (this->is_long_packet_mode_()) {
    // A packet is dropped when no byte arrives for the air time of a full FIFO
    this->applied_.idle_timeout_ms =
        std::max<uint32_t>((8u * FIFO_SIZE * 1000u) / this->bitrate_, PACKET_IDLE_TIMEOUT_MIN_MS);
  }
#endif

  // toggle chip reset
  pulse_pin(this->rst_pin_, false, 1000);
  delayMicroseconds(10000);

  // check silicon version to make sure hw is ok
  if (this->read_register_(REG_VERSION) != 0x12) {
    return LOG_STR("Unsupported chip version");
  }

  // enter sleep mode
  if (!this->set_mode_(MOD_FSK, MODE_SLEEP)) {
    return set_mode_failure();
  }

  this->write_frequency_(this->frequency_);

  // enter standby mode
  if (!this->set_mode_(MOD_FSK, MODE_STDBY)) {
    return set_mode_failure();
  }

  // run image cal
  const LogString *reason = this->image_cal_();
  if (reason != nullptr) {
    return reason;
  }

  // go back to sleep
  if (!this->set_mode_(this->modulation_, MODE_SLEEP)) {
    return set_mode_failure();
  }

  // config pa
  if (this->pa_pin_ == PA_PIN_BOOST) {
    this->pa_power_ = clamp(this->pa_power_, (uint8_t) 2, (uint8_t) 17);
    this->write_register_(REG_PA_CONFIG, (this->pa_power_ - 2) | this->pa_pin_ | PA_MAX_POWER);
  } else {
    this->pa_power_ = clamp_at_most(this->pa_power_, (uint8_t) 14);
    this->write_register_(REG_PA_CONFIG, (this->pa_power_ - 0) | this->pa_pin_ | PA_MAX_POWER);
  }
  if (this->modulation_ != MOD_LORA) {
    this->write_register_(REG_PA_RAMP, this->pa_ramp_ | this->shaping_);
  } else {
    this->write_register_(REG_PA_RAMP, this->pa_ramp_);
  }

  // configure modem
  if (this->modulation_ != MOD_LORA) {
    this->configure_fsk_ook_();
  } else {
    this->configure_lora_();
  }

#ifdef USE_SX127X_LONG_PACKET
  if (this->is_long_packet_mode_()) {
    this->reset_long_packet_rx_();
    if (this->dio1_pin_ == nullptr) {
      ESP_LOGW(TAG, "Long packets need dio1_pin");
    }
  }
#endif

  // switch to rx or sleep
  if (!this->restore_()) {
    return set_mode_failure();
  }
  return nullptr;
}

void SX127x::configure_fsk_ook_() {
  // set the channel bw
  this->write_register_(REG_RX_BW, progmem_read_byte(&BW_FSK_OOK[this->bandwidth_]));

  // set fdev
  uint16_t fdev = clamp_at_most((this->deviation_ * 4096) / 250000, uint32_t{0x3FFF});
  this->write_register16_(REG_FDEV_MSB, fdev);

  // set bitrate
  uint16_t bitrate = (FXOSC + this->bitrate_ / 2) / this->bitrate_;  // round up
  this->write_register16_(REG_BITRATE_MSB, bitrate);

  // configure rx and afc
  this->write_register_(REG_AFC_BW, progmem_read_byte(&BW_FSK_OOK[this->afc_bandwidth_]));
  uint8_t trigger = (this->preamble_detect_ > 0) ? TRIGGER_PREAMBLE : TRIGGER_RSSI;
  this->write_register_(REG_AFC_FEI, AFC_AUTO_CLEAR_ON);
  if (this->modulation_ == MOD_FSK) {
    this->write_register_(REG_RX_CONFIG, AFC_AUTO_ON | AGC_AUTO_ON | trigger);
  } else {
    this->write_register_(REG_RX_CONFIG, AGC_AUTO_ON | trigger);
  }

  // configure packet mode
  if (this->packet_mode_) {
    uint8_t crc_mode = (this->crc_enable_) ? CRC_ON : CRC_OFF;
#ifdef USE_SX127X_LONG_PACKET
    const bool long_packet = this->is_long_packet_mode_();
#else
    const bool long_packet = false;
#endif
    this->write_register_(REG_FIFO_THRESH, TX_START_FIFO_EMPTY | (long_packet ? FIFO_THRESHOLD_HALF : 0));
    if (long_packet) {
      // Unlimited length format: PacketFormat=fixed, PayloadLength=0. The total length (known
      // upfront or resolved from a lambda) is tracked entirely in software; see handle_long_packet_().
      this->write_register_(REG_PAYLOAD_LENGTH_LSB, 0);
      this->write_register_(REG_PACKET_CONFIG_1, crc_mode | FIXED_LENGTH);
    } else if (this->payload_length_ > 0) {
      this->write_register_(REG_PAYLOAD_LENGTH_LSB, this->payload_length_);
      this->write_register_(REG_PACKET_CONFIG_1, crc_mode | FIXED_LENGTH);
    } else {
      this->write_register_(REG_PAYLOAD_LENGTH_LSB, this->get_max_packet_size());
      this->write_register_(REG_PACKET_CONFIG_1, crc_mode | VARIABLE_LENGTH);
    }
    this->write_register_(REG_PACKET_CONFIG_2, PACKET_MODE);
  } else {
    this->write_register_(REG_PACKET_CONFIG_2, CONTINUOUS_MODE);
  }
  uint8_t dio_mapping = DIO0_MAPPING_00;
#ifdef USE_SX127X_LONG_PACKET
  if (this->is_long_packet_mode_()) {
    dio_mapping |= DIO1_MAPPING_FIFO_EMPTY;
  }
#endif
  this->write_register_(REG_DIO_MAPPING1, dio_mapping);

  // config bit synchronizer
  uint8_t polarity = (this->preamble_polarity_ == 0xAA) ? PREAMBLE_AA : PREAMBLE_55;
  if (!this->sync_value_.empty()) {
    uint8_t size = this->sync_value_.size() - 1;
    this->write_register_(REG_SYNC_CONFIG, AUTO_RESTART_PLL_LOCK | polarity | SYNC_ON | size);
    for (uint32_t i = 0; i < this->sync_value_.size(); i++) {
      this->write_register_(REG_SYNC_VALUE1 + i, this->sync_value_[i]);
    }
  } else {
    this->write_register_(REG_SYNC_CONFIG, AUTO_RESTART_PLL_LOCK | polarity);
  }

  // config preamble detector
  if (this->preamble_detect_ > 0) {
    uint8_t size = (this->preamble_detect_ - 1) << PREAMBLE_DETECTOR_SIZE_SHIFT;
    uint8_t tol = this->preamble_errors_ << PREAMBLE_DETECTOR_TOL_SHIFT;
    this->write_register_(REG_PREAMBLE_DETECT, PREAMBLE_DETECTOR_ON | size | tol);
  } else {
    this->write_register_(REG_PREAMBLE_DETECT, PREAMBLE_DETECTOR_OFF);
  }
  this->write_register16_(REG_PREAMBLE_SIZE_MSB, this->preamble_size_);

  // config sync generation and setup ook threshold
  uint8_t bitsync = this->bitsync_ ? BIT_SYNC_ON : BIT_SYNC_OFF;
  this->write_register_(REG_OOK_PEAK, bitsync | OOK_THRESH_STEP_0_5 | OOK_THRESH_PEAK);
  this->write_register_(REG_OOK_AVG, OOK_AVG_RESERVED | OOK_THRESH_DEC_1_8);

  // set rx floor
  this->write_register_(REG_OOK_FIX, 256 + int(this->rx_floor_ * 2.0f));
  this->write_register_(REG_RSSI_THRESH, std::abs(int(this->rx_floor_ * 2.0f)));
}

void SX127x::configure_lora_() {
  // config modem
  uint8_t header_mode = this->payload_length_ > 0 ? IMPLICIT_HEADER : EXPLICIT_HEADER;
  uint8_t crc_mode = (this->crc_enable_) ? RX_PAYLOAD_CRC_ON : RX_PAYLOAD_CRC_OFF;
  uint8_t spreading_factor = this->spreading_factor_ << SPREADING_FACTOR_SHIFT;
  this->write_register_(REG_MODEM_CONFIG1,
                        progmem_read_byte(&BW_LORA[this->bandwidth_]) | this->coding_rate_ | header_mode);
  this->write_register_(REG_MODEM_CONFIG2, spreading_factor | crc_mode);

  // config fifo and payload length
  this->write_register_(REG_FIFO_TX_BASE_ADDR, 0x00);
  this->write_register_(REG_FIFO_RX_BASE_ADDR, 0x00);
  this->write_register_(REG_PAYLOAD_LENGTH, std::max(this->payload_length_, (uint32_t) 1));

  // config preamble
  if (this->preamble_size_ >= 6) {
    this->write_register16_(REG_PREAMBLE_LEN_MSB, this->preamble_size_);
  }

  // optimize detection
  float duration = 1000.0f * (1UL << this->spreading_factor_) / BW_HZ[this->bandwidth_];
  if (duration > 16) {
    this->write_register_(REG_MODEM_CONFIG3, MODEM_AGC_AUTO_ON | LOW_DATA_RATE_OPTIMIZE_ON);
  } else {
    this->write_register_(REG_MODEM_CONFIG3, MODEM_AGC_AUTO_ON);
  }
  if (this->spreading_factor_ == 6) {
    this->write_register_(REG_DETECT_OPTIMIZE, 0xC5);
    this->write_register_(REG_DETECT_THRESHOLD, 0x0C);
  } else {
    this->write_register_(REG_DETECT_OPTIMIZE, 0xC3);
    this->write_register_(REG_DETECT_THRESHOLD, 0x0A);
  }

  this->write_high_bw_optimize_(this->frequency_);

  // config sync word
  if (!this->sync_value_.empty()) {
    this->write_register_(REG_SYNC_WORD, this->sync_value_[0]);
  }
}

// Errata note section 2.1: LoRa at 500 kHz reaches the datasheet sensitivity only with these settings, which depend
// on the frequency band. Outside the two bands the errata covers, the chip default (0x03, automatic) is right.
void SX127x::write_high_bw_optimize_(uint32_t frequency) {
  if (!this->applied_.lora_500khz) {
    return;
  }
  if (frequency >= 862000000) {
    this->write_register_(REG_HIGH_BW_OPTIMIZE_1, 0x02);
    this->write_register_(REG_HIGH_BW_OPTIMIZE_2, 0x64);
  } else if (frequency >= 410000000 && frequency <= 525000000) {
    this->write_register_(REG_HIGH_BW_OPTIMIZE_1, 0x02);
    this->write_register_(REG_HIGH_BW_OPTIMIZE_2, 0x7F);
  } else {
    this->write_register_(REG_HIGH_BW_OPTIMIZE_1, 0x03);
  }
}

size_t SX127x::get_max_packet_size() {
  if (this->applied_.payload_length > 0) {
    return this->applied_.payload_length;
  }
  if (this->applied_.modulation == MOD_LORA) {
    return SX127X_MAX_PACKET_SIZE;
  }
  // The 64 byte FIFO also holds the length byte
  return FIFO_SIZE - 1;
}

SX127xError SX127x::transmit_packet(const uint8_t *data, size_t len) {
  SX127xError result = this->start_transmit_(nullptr, data, len, TRANSMIT_TIMEOUT_MS);
  if (result == SX127xError::SX127X_ERROR_NONE) {
    // Without a listener this send cannot be cancelled or replaced
    result = SX127xError::SX127X_ERROR_NOT_READY;
    while (this->is_transmitting() && !this->poll_transmit_(millis(), result)) {
      App.feed_wdt();
    }
  }
  // BUSY: another packet, being sent or waiting to be read, has the radio; not a fault
  if (result == SX127xError::SX127X_ERROR_BUSY) {
    ESP_LOGD(TAG, "Packet send failed: %s", LOG_STR_ARG(SX127xErrorStrings::get_log_str(result)));
  } else if (result != SX127xError::SX127X_ERROR_NONE) {
    ESP_LOGW(TAG, "Packet send failed: %s", LOG_STR_ARG(SX127xErrorStrings::get_log_str(result)));
  }
  return result;
}

SX127xError SX127x::start_transmit_async(SX127xTransmitListener *listener, const uint8_t *data, size_t len,
                                         uint32_t timeout_ms) {
  if (listener == nullptr || timeout_ms == 0 || timeout_ms > MAX_TRANSMIT_TIMEOUT_MS) {
    return SX127xError::SX127X_ERROR_INVALID_PARAMS;
  }
  return this->start_transmit_(listener, data, len, timeout_ms);
}

SX127xError SX127x::start_transmit_(SX127xTransmitListener *listener, const uint8_t *data, size_t len,
                                    uint32_t timeout_ms) {
  // Callers such as a template number's on_value can run before setup() or after a failed setup
  if (!this->is_ready() || this->state_ == RadioState::RADIO_STATE_NEEDS_CONFIGURATION) {
    return SX127xError::SX127X_ERROR_NOT_READY;
  }
  if (this->state_ != RadioState::RADIO_STATE_IDLE) {
    return SX127xError::SX127X_ERROR_BUSY;
  }
#ifdef USE_SX127X_LONG_PACKET
  if (this->is_long_packet_mode_()) {
    // Long packet TX would need chunked FIFO refills; not implemented, RX-only.
    ESP_LOGE(TAG, "Long packet TX is not supported");
    return SX127xError::SX127X_ERROR_INVALID_PARAMS;
  }
#endif
  if (data == nullptr || len == 0 || len > this->get_max_packet_size() ||
      (this->applied_.payload_length > 0 && this->applied_.payload_length != len)) {
    return SX127xError::SX127X_ERROR_INVALID_PARAMS;
  }
  if (this->dio0_pin_ == nullptr) {
    ESP_LOGE(TAG, "DIO0 pin not configured, cannot wait for transmit completion");
    return SX127xError::SX127X_ERROR_INVALID_PARAMS;
  }

  if (!this->set_mode_(this->applied_.modulation, MODE_STDBY)) {
    this->fail_(set_mode_failure());
    return SX127xError::SX127X_ERROR_NOT_READY;
  }
  if (this->hold_received_()) {
    return SX127xError::SX127X_ERROR_BUSY;
  }
  if (this->applied_.modulation == MOD_LORA) {
    if (this->applied_.payload_length == 0) {
      this->write_register_(REG_PAYLOAD_LENGTH, len);
    }
    this->write_register_(REG_IRQ_FLAGS, 0xFF);
    this->write_register_(REG_FIFO_ADDR_PTR, 0);
  } else if (this->applied_.payload_length == 0) {
    this->write_register_(REG_FIFO, len);
  }
  this->write_registers_(REG_FIFO, data, len);
  if (!this->enter_tx_()) {
    this->fail_(set_mode_failure());
    return SX127xError::SX127X_ERROR_NOT_READY;
  }
  this->tx_ = {listener, millis(), timeout_ms};
  this->state_ = RadioState::RADIO_STATE_TRANSMITTING;
  this->enable_loop();
  return SX127xError::SX127X_ERROR_NONE;
}

bool SX127x::poll_transmit_(uint32_t now, SX127xError &result) {
  if (!this->is_transmitting()) {
    return false;
  }
  // DIO0 is TX_DONE in LoRa, and PacketSent in FSK and OOK while transmitting
  if (this->dio0_pin_->digital_read()) {
    result = SX127xError::SX127X_ERROR_NONE;
  } else if (static_cast<int32_t>(now - this->tx_.started_ms) >= static_cast<int32_t>(this->tx_.timeout_ms)) {
    // Signed, as the cached loop time can precede the start
    result = SX127xError::SX127X_ERROR_TIMEOUT;
  } else {
    return false;
  }
  result = this->finish_transmit_(result);
  return true;
}

bool SX127x::cancel_transmit_async(SX127xTransmitListener *listener) {
  if (!this->is_transmitting() || listener == nullptr || listener != this->tx_.listener) {
    return false;
  }
  this->finish_transmit_(SX127xError::SX127X_ERROR_CANCELLED);
  return true;
}

// The only place a send ends; state is committed before the listener runs
SX127xError SX127x::finish_transmit_(SX127xError result) {
  SX127xTransmitListener *listener = std::exchange(this->tx_.listener, nullptr);
  if (this->restore_()) {
    this->state_ = RadioState::RADIO_STATE_IDLE;
  } else {
    this->fail_(set_mode_failure());
  }
  if (listener != nullptr) {
    listener->on_transmit_complete(result);
  }
  return result;
}

bool SX127x::restore_() {
  // Via standby: the chip ignores RX while a packet is still going out
  return this->set_mode_(this->applied_.modulation, MODE_STDBY) && this->resume_();
}

bool SX127x::resume_() {
  if (this->applied_.modulation == MOD_LORA) {
    this->write_register_(REG_IRQ_FLAGS, 0xFF);
  }
  return this->applied_.rx_start ? this->enter_rx_() : this->set_mode_(this->applied_.modulation, MODE_SLEEP);
}

float SX127x::get_rssi_instant() {
  if (this->state_ != RadioState::RADIO_STATE_IDLE) {
    return NAN;
  }
  // The mode register, not rx_start: an action can start or stop receiving
  const uint8_t mode = this->read_register_(REG_OP_MODE) & MODE_MASK;
  // With a preamble trigger the chip can report FS-RX while it listens; set_mode_() accepts it for RX too
  if (mode != MODE_RX && mode != MODE_RX_SINGLE && mode != MODE_RX_FS) {
    return NAN;
  }
  if (this->applied_.modulation == MOD_LORA) {
    // The modem status follows the signal from its preamble on, so it is never left set
    if ((this->read_register_(REG_IRQ_FLAGS) & RX_DONE) != 0 ||
        (this->read_register_(REG_MODEM_STAT) &
         (MODEM_STAT_SIGNAL_DETECTED | MODEM_STAT_SIGNAL_SYNCHRONIZED | MODEM_STAT_HEADER_VALID)) != 0) {
      return NAN;
    }
    return (float) this->read_register_(REG_RSSI_VALUE) -
           (this->applied_.frequency > 700000000 ? RSSI_OFFSET_HF : RSSI_OFFSET_LF);
  }
#ifdef USE_SX127X_LONG_PACKET
  if (this->packet_received_length_ > 0) {
    return NAN;
  }
#endif
  // Bytes in the FIFO belong to a packet that is arriving or has not been read yet
  if (this->applied_.packet_mode &&
      (this->read_register_(REG_IRQ_FLAGS2) & (PAYLOAD_READY | FIFO_EMPTY)) != FIFO_EMPTY) {
    return NAN;
  }
  const uint8_t flags1 = this->read_register_(REG_IRQ_FLAGS_1);
  if (flags1 & IRQ_FLAGS_1_SYNC_ADDRESS_MATCH) {
    return NAN;
  }
  if ((flags1 & IRQ_FLAGS_1_PREAMBLE_DETECT) == 0) {
    this->preamble_seen_ = false;
    return rssi_dbm(this->read_register_(REG_RSSI_VALUE_FSK));
  }
  const uint32_t now = App.get_loop_component_start_time();
  if (!this->preamble_seen_) {
    this->preamble_seen_ = true;
    this->preamble_seen_ms_ = now;
  } else if (now - this->preamble_seen_ms_ >= this->applied_.preamble_hold_ms) {
    // The flag stays set when no sync word follows: a lone preamble, or noise taken as one
    this->write_register_(REG_IRQ_FLAGS_1, IRQ_FLAGS_1_PREAMBLE_DETECT);
    this->preamble_seen_ = false;
  }
  return NAN;
}

bool SX127x::is_receiving() {
  if (this->state_ == RadioState::RADIO_STATE_HOLDING_RX) {
    return true;
  }
  // A radio that sleeps after sending is not listening
  if (this->state_ != RadioState::RADIO_STATE_IDLE || !this->applied_.rx_start) {
    return false;
  }
#ifdef USE_SX127X_LONG_PACKET
  if (this->is_long_packet_mode_()) {
    // Reception restarts after every packet, which clears the sync word flag
    return this->packet_received_length_ > 0 ||
           (this->read_register_(REG_IRQ_FLAGS_1) & IRQ_FLAGS_1_SYNC_ADDRESS_MATCH) != 0;
  }
#endif
  if (this->dio0_pin_ == nullptr) {
    return false;
  }
  const bool lora = this->applied_.modulation == MOD_LORA;
  // In receive mode DIO0 signals a received packet that loop() has not read yet. In LoRa it also signals TX_DONE
  // after the TX mode action.
  if (this->dio0_pin_->digital_read() && (!lora || (this->read_register_(REG_IRQ_FLAGS) & RX_DONE) != 0)) {
    return true;
  }
  if (!lora) {
    // Set from the sync word until the packet has been read; the preamble flag stays set when no sync word follows
    return (this->read_register_(REG_IRQ_FLAGS_1) & IRQ_FLAGS_1_SYNC_ADDRESS_MATCH) != 0;
  }
  return (this->read_register_(REG_MODEM_STAT) &
          (MODEM_STAT_SIGNAL_DETECTED | MODEM_STAT_SIGNAL_SYNCHRONIZED | MODEM_STAT_HEADER_VALID)) != 0;
}

bool SX127x::hold_received_() {
  // A packet received before standby stays in the FIFO for loop()
  if (!this->packet_waiting_()) {
    return false;
  }
  this->state_ = RadioState::RADIO_STATE_HOLDING_RX;
  this->enable_loop();
  return true;
}

void SX127x::write_frequency_(uint32_t frequency) {
  uint64_t frf = ((uint64_t) frequency << 19) / FXOSC;
  uint8_t frf_bytes[3];
  put_be24(frf_bytes, static_cast<uint32_t>(frf));
  this->write_registers_(REG_FRF_MSB, frf_bytes, sizeof(frf_bytes));
}

bool SX127x::packet_waiting_() {
  if (this->applied_.modulation == MOD_LORA) {
    const uint8_t flags = this->read_register_(REG_IRQ_FLAGS);
    return (flags & RX_DONE) != 0 && (flags & PAYLOAD_CRC_ERROR) == 0;
  }
  return this->applied_.packet_mode && (this->read_register_(REG_IRQ_FLAGS2) & PAYLOAD_READY) != 0;
}

void SX127x::call_listeners_(std::span<const uint8_t> packet, float rssi, float snr) {
  for (auto &listener : this->listeners_) {
    listener->on_packet(packet, rssi, snr);
  }
#ifdef USE_SX127X_PACKET_TRIGGER
  if (this->on_packet_ != nullptr)
    this->on_packet_(ByteView(packet.data(), packet.size()), rssi, snr);
#endif
}

#ifdef USE_SX127X_LONG_PACKET
void SX127x::set_payload_length(uint32_t payload_length) {
  if (payload_length > SX127X_PACKET_BUFFER_SIZE) {
    ESP_LOGW(TAG, "Payload length %" PRIu32 " exceeds the receive buffer of %u bytes, ignored", payload_length,
             (unsigned) SX127X_PACKET_BUFFER_SIZE);
    return;
  }
  this->payload_length_ = payload_length;
  this->payload_length_func_ = nullptr;
}

bool SX127x::is_long_packet_mode_() const {
  return this->applied_.packet_mode && this->applied_.modulation != MOD_LORA &&
         (this->applied_.payload_length > FIFO_SIZE || this->applied_.payload_length_func);
}

void SX127x::reset_long_packet_rx_() {
  this->packet_received_length_ = 0;
  // When the length is known upfront (not resolved via payload_length_func_), set it immediately so each
  // drain is capped to the bytes still missing
  this->packet_expected_length_ =
      this->applied_.payload_length_func ? 0 : static_cast<uint16_t>(this->applied_.payload_length);
}

// Always back to RX, unlike restore_(): long packet radios only receive
void SX127x::restart_long_packet_rx_() {
  // set_mode_() clears the FIFO and the long packet state on each mode change
  if (!this->set_mode_(this->applied_.modulation, MODE_STDBY) || !this->enter_rx_()) {
    this->fail_(set_mode_failure());
  }
}

void SX127x::finish_long_packet_() {
  const size_t length = this->packet_expected_length_;
  // Restart RX before dispatching, so a mode set by a callback is kept; the restart leaves the buffer alone
  this->restart_long_packet_rx_();
  this->call_listeners_(std::span(this->packet_).first(length), rssi_dbm(this->long_packet_rssi_), NAN);
}

// Resolves the packet length with the lambda; false once the packet was discarded
bool SX127x::resolve_length_() {
  const int32_t expected =
      this->applied_.payload_length_func(ByteView(this->packet_.data(), this->packet_received_length_));
  const auto received = (unsigned) this->packet_received_length_;
  if (expected < 0) {
    this->restart_long_packet_rx_();
    ESP_LOGVV(TAG, "Long packet length lambda discarded packet: received=%u", received);
    return false;
  }
  if (expected > 0) {
    if ((size_t) expected > this->packet_.size()) {
      this->discard_too_long_(expected);
      return false;
    }
    if ((size_t) expected + FIFO_THRESHOLD_HALF + 1 < received) {
      this->restart_long_packet_rx_();
      ESP_LOGW(TAG, "Invalid computed packet length, discarding packet: length=%" PRId32 " received=%u", expected,
               received);
      return false;
    }
    this->packet_expected_length_ = static_cast<uint16_t>(expected);
    ESP_LOGVV(TAG, "Resolved packet length: received=%u expected=%u", received,
              (unsigned) this->packet_expected_length_);
  }
  return true;
}

// length 0: the buffer filled before the length was known
void SX127x::discard_too_long_(uint32_t length) {
  this->restart_long_packet_rx_();
  const unsigned size = this->packet_.size();
  ESP_LOGW(TAG, "Discarding packet: length %s %" PRIu32 " bytes, buffer %u",
           length == 0 ? LOG_STR_LITERAL("unresolved after") : LOG_STR_LITERAL("is"),
           length == 0 ? static_cast<uint32_t>(size) : length, size);
}

void SX127x::handle_long_packet_(uint8_t irq2) {
  // Drain until FifoEmpty in this pass: the chip reports no byte count, and a pass that leaves bytes behind
  // gets no FifoEmpty edge to wake the loop before the FIFO overruns. The packet length bounds the loop.
  while (true) {
    // Each discard restarts reception before it logs: a log listener may change the mode or configure the radio
    if (irq2 & FIFO_OVERRUN) {
      const auto received = (unsigned) this->packet_received_length_;
      const auto expected = (unsigned) this->packet_expected_length_;
      this->restart_long_packet_rx_();
      ESP_LOGW(TAG, "FIFO overrun during long packet RX, restarting: received=%u expected=%u", received, expected);
      return;
    }
    if (irq2 & FIFO_EMPTY) {
      return;
    }

    // FifoLevel guarantees strictly more than FIFO_THRESHOLD_HALF bytes are present, otherwise at
    // least 1 byte (the tail end) is available.
    // Capped to the bytes still missing, or to the buffer while the length is unknown
    const size_t limit = this->packet_expected_length_ > 0 ? this->packet_expected_length_ : this->packet_.size();
    const size_t to_read =
        std::min<size_t>((irq2 & FIFO_LEVEL) ? FIFO_THRESHOLD_HALF + 1 : 1, limit - this->packet_received_length_);

    // Read through an aligned buffer: for an unaligned target the ESP32 SPI driver allocates a bounce buffer.
    // Padded to whole words, since DMA writes the receive buffer in 4-byte units.
    alignas(4) uint8_t staged[(FIFO_THRESHOLD_HALF + 1 + 3) & ~3u];
    const size_t old_size = this->packet_received_length_;
    if (old_size == 0) {
      // The RSSI register follows the live signal; sample it while the packet is still on air
      this->long_packet_rssi_ = this->read_register_(REG_RSSI_VALUE_FSK);
    }
    this->read_fifo_(std::span(staged, to_read));
    std::memcpy(this->packet_.data() + old_size, staged, to_read);
    this->packet_received_length_ = static_cast<uint16_t>(old_size + to_read);
    this->packet_last_byte_ms_ = App.get_loop_component_start_time();
    ESP_LOGVV(TAG, "Drained RX FIFO: read=%u received=%u expected=%u", (unsigned) to_read,
              (unsigned) this->packet_received_length_, (unsigned) this->packet_expected_length_);

    if (this->packet_expected_length_ == 0 && this->applied_.payload_length_func && !this->resolve_length_()) {
      return;
    }

    // The buffer is full and the length is still unknown
    if (this->packet_expected_length_ == 0 && this->packet_received_length_ >= this->packet_.size()) {
      this->discard_too_long_(0);
      return;
    }

    if (this->packet_expected_length_ > 0 && this->packet_received_length_ >= this->packet_expected_length_) {
      this->finish_long_packet_();
      return;
    }

    irq2 = this->read_register_(REG_IRQ_FLAGS2);
  }
}

void SX127x::loop_long_packet_() {
  if (this->dio1_pin_ == nullptr) {
    this->disable_loop();
    return;
  }
  uint8_t irq2 = this->read_register_(REG_IRQ_FLAGS2);
  if (this->packet_received_length_ > 0) {
    // Bytes waiting in the FIFO get one more FIFO fill time: without an overrun, the gap held that much silence
    const uint32_t timeout_ms = this->applied_.idle_timeout_ms;
    const uint32_t idle_ms = App.get_loop_component_start_time() - this->packet_last_byte_ms_;
    if (idle_ms > ((irq2 & FIFO_EMPTY) ? timeout_ms : 2 * timeout_ms)) {
      const auto received = (unsigned) this->packet_received_length_;
      const auto expected = (unsigned) this->packet_expected_length_;
      this->restart_long_packet_rx_();
      ESP_LOGW(TAG, "Packet receive timeout, discarding packet: received=%u expected=%u", received, expected);
      return;
    }
  }
  if (irq2 & FIFO_EMPTY) {
    // DIO1's interrupt wakes the loop; while a reception is in progress it keeps running for the timeout
    if (this->packet_received_length_ == 0 && this->dio1_pin_->is_internal()) {
      this->disable_loop();
    }
    return;
  }
  this->handle_long_packet_(irq2);
}
#endif

void SX127x::loop() {
  switch (this->state_) {
    case RadioState::RADIO_STATE_TRANSMITTING: {
      SX127xError result;
      this->poll_transmit_(App.get_loop_component_start_time(), result);
      return;
    }
    case RadioState::RADIO_STATE_HOLDING_RX:
      this->receive_();
      return;
    case RadioState::RADIO_STATE_IDLE:
#ifdef USE_SX127X_LONG_PACKET
      if (this->is_long_packet_mode_()) {
        this->loop_long_packet_();
        return;
      }
#endif
      if (this->dio0_pin_ == nullptr) {
        this->disable_loop();
        return;
      }
      // DIO0's interrupt wakes the loop
      if (this->dio0_pin_->is_internal()) {
        this->disable_loop();
      }
      if (this->dio0_pin_->digital_read()) {
        this->receive_();
      }
      return;
    default:
      // configure() wakes the loop
      this->disable_loop();
      return;
  }
}

void SX127x::receive_() {
  const bool holding = this->state_ == RadioState::RADIO_STATE_HOLDING_RX;
  bool received = false;
  // Lengths come from 8-bit registers, so every packet fits the buffer
  std::span<uint8_t> packet;
  float rssi = 0.0f;
  float snr = NAN;  // FSK and OOK have no SNR
  if (this->applied_.modulation == MOD_LORA) {
    uint8_t status = this->read_register_(REG_IRQ_FLAGS);
    this->write_register_(REG_IRQ_FLAGS, 0xFF);
    if ((status & RX_DONE) != 0 && (status & PAYLOAD_CRC_ERROR) == 0) {
      uint8_t bytes = this->read_register_(REG_NB_RX_BYTES);
      uint8_t addr = this->read_register_(REG_FIFO_RX_CURR_ADDR);
      uint8_t raw_rssi = this->read_register_(REG_PKT_RSSI_VALUE);
      int8_t raw_snr = (int8_t) this->read_register_(REG_PKT_SNR_VALUE);
      packet = std::span(this->packet_).first(bytes);
      this->write_register_(REG_FIFO_ADDR_PTR, addr);
      this->read_fifo_(packet);
      rssi = (float) raw_rssi - (this->applied_.frequency > 700000000 ? RSSI_OFFSET_HF : RSSI_OFFSET_LF);
      snr = (float) raw_snr / 4;
      received = true;
    }
  } else if (this->applied_.packet_mode && (this->read_register_(REG_IRQ_FLAGS2) & PAYLOAD_READY) != 0) {
    uint8_t payload_length = this->applied_.payload_length;
    if (payload_length == 0) {
      payload_length = this->read_register_(REG_FIFO);
    }
    // Best effort: sampled after PayloadReady, so a very short packet may read the noise floor. Read before
    // emptying the FIFO, which restarts the receiver (AutoRestartRxMode). Long packets sample on the first drain.
    rssi = rssi_dbm(this->read_register_(REG_RSSI_VALUE_FSK));
    packet = std::span(this->packet_).first(payload_length);
    this->read_fifo_(packet);
    received = true;
  }
  if (holding) {
    if (this->restore_()) {
      this->state_ = RadioState::RADIO_STATE_IDLE;
    } else {
      this->fail_(set_mode_failure());
    }
  }
  if (received) {
    this->call_listeners_(packet, rssi, snr);
  }
}

const LogString *SX127x::image_cal_() {
  if (this->applied_.modulation == MOD_LORA) {
    if (!this->set_mode_(MOD_FSK, MODE_SLEEP) || !this->set_mode_(MOD_FSK, MODE_STDBY)) {
      return set_mode_failure();
    }
  }
  if (this->auto_cal_) {
    this->write_register_(REG_IMAGE_CAL, IMAGE_CAL_START | AUTO_IMAGE_CAL_ON | TEMP_THRESHOLD_10C);
  } else {
    this->write_register_(REG_IMAGE_CAL, IMAGE_CAL_START);
  }
  uint32_t start = millis();
  while (this->read_register_(REG_IMAGE_CAL) & IMAGE_CAL_RUNNING) {
    if (millis() - start > 20) {
      return LOG_STR("Image cal failure");
    }
  }
  if (this->applied_.modulation == MOD_LORA) {
    if (!this->set_mode_(this->applied_.modulation, MODE_SLEEP) ||
        !this->set_mode_(this->applied_.modulation, MODE_STDBY)) {
      return set_mode_failure();
    }
  }
  return nullptr;
}

void SX127x::run_image_cal() {
  if (!this->can_change_mode_()) {
    return;
  }
  const LogString *reason = this->image_cal_();
  if (reason != nullptr) {
    this->fail_(reason);
  }
}

bool SX127x::set_mode_(uint8_t modulation, uint8_t mode) {
  uint32_t start = millis();
  this->write_register_(REG_OP_MODE, modulation | mode);
  while (true) {
    uint8_t curr = this->read_register_(REG_OP_MODE) & MODE_MASK;
    if ((curr == mode) || (mode == MODE_RX && curr == MODE_RX_FS)) {
      if (mode == MODE_SLEEP) {
        this->write_register_(REG_OP_MODE, modulation | mode);
      }
#ifdef USE_SX127X_LONG_PACKET
      if (this->is_long_packet_mode_()) {
        // Drop a partial packet on any mode change; leaving Rx does not clear the FIFO, writing FifoOverrun does
        this->write_register_(REG_IRQ_FLAGS2, FIFO_OVERRUN);
        this->reset_long_packet_rx_();
      }
#endif
      return true;
    }
    if (millis() - start > MODE_TIMEOUT_MS) {
      return false;
    }
  }
}

bool SX127x::enter_rx_() {
  if (this->applied_.modulation == MOD_LORA) {
    this->write_register_(REG_IRQ_FLAGS_MASK, 0x00);
    this->write_register_(REG_DIO_MAPPING1, DIO0_MAPPING_00);
  }
  return this->set_mode_(this->applied_.modulation, MODE_RX);
}

bool SX127x::enter_tx_() {
  if (this->applied_.modulation == MOD_LORA) {
    this->write_register_(REG_IRQ_FLAGS_MASK, 0x00);
    this->write_register_(REG_DIO_MAPPING1, DIO0_MAPPING_01);
  }
  return this->set_mode_(this->applied_.modulation, MODE_TX);
}

bool SX127x::can_change_mode_() {
  if (this->state_ == RadioState::RADIO_STATE_IDLE) {
    return true;
  }
  ESP_LOGW(TAG, "Radio unavailable, mode change ignored");
  return false;
}

void SX127x::change_mode_(uint8_t mode) {
  if (!this->can_change_mode_()) {
    return;
  }
  bool ok;
  if (mode == MODE_RX) {
    ok = this->enter_rx_();
  } else if (mode == MODE_TX) {
    ok = this->enter_tx_();
  } else {
    ok = this->set_mode_(this->applied_.modulation, mode);
  }
  if (!ok) {
    this->fail_(set_mode_failure());
  }
}

void SX127x::retune(uint32_t frequency) {
  if (frequency < MIN_FREQUENCY || frequency > MAX_FREQUENCY) {
    ESP_LOGW(TAG, "Frequency %" PRIu32 " Hz out of range, ignored", frequency);
    return;
  }
  const bool configured = this->state_ != RadioState::RADIO_STATE_NEEDS_CONFIGURATION;
  if (configured && !this->can_retune_()) {
    ESP_LOGW(TAG, "Radio unavailable, frequency change ignored");
    return;
  }
  // Kept for the next configuration, which is all an unconfigured radio gets
  this->frequency_ = frequency;
  if (!configured) {
    return;
  }
  if (!this->set_mode_(this->applied_.modulation, MODE_STDBY)) {
    this->fail_(set_mode_failure());
    return;
  }
  this->applied_.frequency = frequency;
  this->write_frequency_(frequency);
  this->write_high_bw_optimize_(frequency);
  // Entering RX clears a received packet's flag, so loop() reads it first
  if (!this->hold_received_() && !this->resume_()) {
    this->fail_(set_mode_failure());
  }
}

bool SX127x::can_retune_() {
  if (this->state_ != RadioState::RADIO_STATE_IDLE) {
    return false;
  }
#ifdef USE_SX127X_LONG_PACKET
  // The mode change drops a long packet that is partly read or still in the FIFO
  if (this->is_long_packet_mode_() &&
      (this->packet_received_length_ > 0 || (this->read_register_(REG_IRQ_FLAGS2) & FIFO_EMPTY) == 0)) {
    return false;
  }
#endif
  return true;
}

void SX127x::set_mode_rx() { this->change_mode_(MODE_RX); }

void SX127x::set_mode_tx() {
#ifdef USE_SX127X_LONG_PACKET
  if (this->is_long_packet_mode_()) {
    ESP_LOGW(TAG, "TX is not supported with long packets");
    return;
  }
#endif
  this->change_mode_(MODE_TX);
}

void SX127x::set_mode_standby() { this->change_mode_(MODE_STDBY); }

void SX127x::set_mode_sleep() { this->change_mode_(MODE_SLEEP); }

void SX127x::dump_config() {
  ESP_LOGCONFIG(TAG, "SX127x:");
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_PIN("  RST Pin: ", this->rst_pin_);
  LOG_PIN("  DIO0 Pin: ", this->dio0_pin_);
#ifdef USE_SX127X_LONG_PACKET
  LOG_PIN("  DIO1 Pin: ", this->dio1_pin_);
#endif
  const char *pa_pin = "RFO";
  if (this->pa_pin_ == PA_PIN_BOOST) {
    pa_pin = "BOOST";
  }
  ESP_LOGCONFIG(TAG,
                "  Auto Cal: %s\n"
                "  Frequency: %" PRIu32 " Hz\n"
                "  Bandwidth: %" PRIu32 " Hz\n"
                "  PA Pin: %s\n"
                "  PA Power: %" PRIu8 " dBm\n"
                "  PA Ramp: %" PRIu16 " us",
                TRUEFALSE(this->auto_cal_), this->frequency_, BW_HZ[this->bandwidth_], pa_pin, this->pa_power_,
                progmem_read_uint16(&RAMP[this->pa_ramp_]));
  if (this->modulation_ == MOD_FSK) {
    ESP_LOGCONFIG(TAG,
                  "  Deviation: %" PRIu32 " Hz\n"
                  "  AFC Bandwidth: %" PRIu32 " Hz",
                  this->deviation_, BW_HZ[this->afc_bandwidth_]);
  }
  if (this->modulation_ == MOD_LORA) {
    const char *cr = "4/8";
    if (this->coding_rate_ == CODING_RATE_4_5) {
      cr = "4/5";
    } else if (this->coding_rate_ == CODING_RATE_4_6) {
      cr = "4/6";
    } else if (this->coding_rate_ == CODING_RATE_4_7) {
      cr = "4/7";
    }
    ESP_LOGCONFIG(TAG,
                  "  Modulation: LORA\n"
                  "  Preamble Size: %" PRIu16 "\n"
                  "  Spreading Factor: %" PRIu8 "\n"
                  "  Coding Rate: %s\n"
                  "  CRC Enable: %s",
                  this->preamble_size_, this->spreading_factor_, cr, TRUEFALSE(this->crc_enable_));
    if (this->payload_length_ > 0) {
      ESP_LOGCONFIG(TAG, "  Payload Length: %" PRIu32, this->payload_length_);
    }
    if (!this->sync_value_.empty()) {
      ESP_LOGCONFIG(TAG, "  Sync Value: 0x%02x", this->sync_value_[0]);
    }
  } else {
    const char *shaping = "NONE";
    if (this->modulation_ == MOD_FSK) {
      if (this->shaping_ == GAUSSIAN_BT_0_3) {
        shaping = "GAUSSIAN_BT_0_3";
      } else if (this->shaping_ == GAUSSIAN_BT_0_5) {
        shaping = "GAUSSIAN_BT_0_5";
      } else if (this->shaping_ == GAUSSIAN_BT_1_0) {
        shaping = "GAUSSIAN_BT_1_0";
      }
    } else {
      if (this->shaping_ == CUTOFF_BR_X_2) {
        shaping = "CUTOFF_BR_X_2";
      } else if (this->shaping_ == CUTOFF_BR_X_1) {
        shaping = "CUTOFF_BR_X_1";
      }
    }
    ESP_LOGCONFIG(TAG,
                  "  Shaping: %s\n"
                  "  Modulation: %s\n"
                  "  Bitrate: %" PRIu32 "b/s\n"
                  "  Bitsync: %s\n"
                  "  Rx Start: %s\n"
                  "  Rx Floor: %.1f dBm\n"
                  "  Packet Mode: %s",
                  shaping, this->modulation_ == MOD_FSK ? LOG_STR_LITERAL("FSK") : LOG_STR_LITERAL("OOK"),
                  this->bitrate_, TRUEFALSE(this->bitsync_), TRUEFALSE(this->rx_start_), this->rx_floor_,
                  TRUEFALSE(this->packet_mode_));
    if (this->packet_mode_) {
      ESP_LOGCONFIG(TAG, "  CRC Enable: %s", TRUEFALSE(this->crc_enable_));
    }
#ifdef USE_SX127X_LONG_PACKET
    if (this->payload_length_func_) {
      ESP_LOGCONFIG(TAG, "  Payload Length: lambda");
    }
#endif
    if (this->payload_length_ > 0) {
      ESP_LOGCONFIG(TAG, "  Payload Length: %" PRIu32, this->payload_length_);
    }
    if (!this->sync_value_.empty()) {
      char hex_buf[17];  // 8 bytes max = 16 hex chars + null
      ESP_LOGCONFIG(TAG, "  Sync Value: 0x%s",
                    format_hex_to(hex_buf, this->sync_value_.data(), this->sync_value_.size()));
    }
    if (this->preamble_size_ > 0 || this->preamble_detect_ > 0) {
      ESP_LOGCONFIG(TAG,
                    "  Preamble Polarity: 0x%X\n"
                    "  Preamble Size: %" PRIu16 "\n"
                    "  Preamble Detect: %" PRIu8 "\n"
                    "  Preamble Errors: %" PRIu8,
                    this->preamble_polarity_, this->preamble_size_, this->preamble_detect_, this->preamble_errors_);
    }
  }
}

}  // namespace esphome::sx127x
