#include "lr1110.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <cinttypes>

namespace esphome::lr1110 {

ESPHOME_LOG_TAG(TAG, "lr1110");

// Commands
static constexpr uint16_t CMD_GET_VERSION = 0x0101;
static constexpr uint16_t CMD_WRITE_BUFFER = 0x0109;
static constexpr uint16_t CMD_READ_BUFFER = 0x010A;
static constexpr uint16_t CMD_WRITE_REGISTER_MASK = 0x010C;
static constexpr uint16_t CMD_GET_ERRORS = 0x010D;
static constexpr uint16_t CMD_CLEAR_ERRORS = 0x010E;
static constexpr uint16_t CMD_CALIBRATE = 0x010F;
static constexpr uint16_t CMD_CALIBRATE_IMAGE = 0x0111;
static constexpr uint16_t CMD_SET_DIO_AS_RF_SWITCH = 0x0112;
static constexpr uint16_t CMD_SET_DIO_IRQ_PARAMS = 0x0113;
static constexpr uint16_t CMD_CLEAR_IRQ = 0x0114;
static constexpr uint16_t CMD_SET_TCXO_MODE = 0x0117;
static constexpr uint16_t CMD_SET_SLEEP = 0x011B;
static constexpr uint16_t CMD_SET_STANDBY = 0x011C;
static constexpr uint16_t CMD_DRIVE_DIO_IN_SLEEP = 0x012A;
static constexpr uint16_t CMD_GET_RX_BUFFER_STATUS = 0x0203;
static constexpr uint16_t CMD_GET_PACKET_STATUS = 0x0204;
static constexpr uint16_t CMD_SET_RX = 0x0209;
static constexpr uint16_t CMD_SET_TX = 0x020A;
static constexpr uint16_t CMD_SET_RF_FREQUENCY = 0x020B;
static constexpr uint16_t CMD_SET_PACKET_TYPE = 0x020E;
static constexpr uint16_t CMD_SET_MODULATION_PARAMS = 0x020F;
static constexpr uint16_t CMD_SET_PACKET_PARAMS = 0x0210;
static constexpr uint16_t CMD_SET_TX_PARAMS = 0x0211;
static constexpr uint16_t CMD_SET_PA_CONFIG = 0x0215;
static constexpr uint16_t CMD_SET_RX_BOOSTED = 0x0227;
static constexpr uint16_t CMD_SET_LORA_SYNC_WORD = 0x022B;

static constexpr uint32_t IRQ_TX_DONE = 1UL << 2;
static constexpr uint32_t IRQ_RX_DONE = 1UL << 3;
static constexpr uint32_t IRQ_HEADER_ERROR = 1UL << 6;
static constexpr uint32_t IRQ_CRC_ERROR = 1UL << 7;
static constexpr uint32_t IRQ_TIMEOUT = 1UL << 10;
static constexpr uint32_t IRQ_COMMAND_ERROR = 1UL << 22;
static constexpr uint32_t IRQ_ERROR = 1UL << 23;
static constexpr uint32_t IRQ_USED =
    IRQ_TX_DONE | IRQ_RX_DONE | IRQ_HEADER_ERROR | IRQ_CRC_ERROR | IRQ_TIMEOUT | IRQ_COMMAND_ERROR | IRQ_ERROR;
static constexpr uint32_t IRQ_ALL = 0x1BF80FFC;

static constexpr uint16_t ERROR_IMAGE_CALIBRATION = 1U << 4;

static constexpr uint8_t DEVICE_LR1110 = 0x01;
static constexpr uint8_t PACKET_TYPE_LORA = 0x02;
static constexpr uint8_t CALIBRATE_ALL = 0x3F;
static constexpr uint8_t STANDBY_RC = 0x00;
static constexpr uint8_t SLEEP_KEEP_CONFIGURATION = 0x01;
static constexpr uint16_t MIN_FIRMWARE_DRIVE_DIO = 0x0306;
static constexpr uint8_t RAMP_48_US = 0x02;
static constexpr int8_t LOW_POWER_PA_MAX = 14;
static constexpr uint32_t IMAGE_CALIBRATION_STEP = 4000000;

static constexpr uint32_t BOOT_TIMEOUT_MS = 500;
static constexpr uint32_t BUSY_TIMEOUT_MS = 100;
static constexpr uint32_t RECONFIGURE_INTERVAL_ID = 0;
static constexpr uint32_t RECONFIGURE_INTERVAL_MS = 5000;

// Indexed by LR1110Error
PROGMEM_STRING_TABLE(LR1110ErrorStrings, "none", "radio not ready", "invalid length", "radio busy", "timeout",
                     "command failed");

bool LR1110::wait_while_busy_(uint32_t timeout_ms) {
  const uint32_t start = millis();
  while (this->busy_pin_->digital_read()) {
    if (millis() - start > timeout_ms)
      return false;
    App.feed_wdt();
  }
  return true;
}

uint32_t LR1110::busy_timeout_ms_() const {
  // The radio is also busy while the TCXO starts; 32 steps are just under 1 ms
  return BUSY_TIMEOUT_MS + this->tcxo_delay_steps_ / 32;
}

bool LR1110::select_() {
  // Once a command failed, the rest of its sequence is skipped
  if (!this->command_ok_)
    return false;
  if (this->asleep_) {
    // BUSY stays high during sleep; a no-operation command wakes the radio
    this->asleep_ = false;
    this->enable();
    this->transfer_byte(0);
    this->transfer_byte(0);
    this->disable();
    delayMicroseconds(100);
  }
  // Unlike on the SX126x, BUSY has to be low before the radio is selected
  if (!this->wait_while_busy_(this->busy_timeout_ms_())) {
    this->command_ok_ = false;
    return false;
  }
  this->enable();
  return true;
}

void LR1110::deselect_() {
  this->disable();
  // BUSY rises shortly after chip select is released
  delayMicroseconds(1);
}

void LR1110::command_(uint16_t opcode, std::span<const uint8_t> params, std::span<const uint8_t> data) {
  if (!this->select_())
    return;
  this->transfer_byte(opcode >> 8);
  this->transfer_byte(opcode & 0xFF);
  for (uint8_t byte : params)
    this->transfer_byte(byte);
  for (uint8_t byte : data)
    this->transfer_byte(byte);
  this->deselect_();
}

void LR1110::query_(uint16_t opcode, std::span<const uint8_t> params, std::span<uint8_t> response) {
  this->command_(opcode, params);
  if (!this->select_())
    return;
  this->transfer_byte(0);
  this->read_zeros_(response);
}

void LR1110::read_zeros_(std::span<uint8_t> response) {
  // The radio takes anything but zeros sent during a read as a command
  for (uint8_t &byte : response)
    byte = this->transfer_byte(0);
  this->deselect_();
}

uint32_t LR1110::read_irq_() {
  // Two status bytes, then the interrupt flags
  std::array<uint8_t, 6> status{};
  if (this->select_())
    this->read_zeros_(status);
  return encode_uint32(status[2], status[3], status[4], status[5]);
}

void LR1110::clear_irq_(uint32_t irq) {
  std::array<uint8_t, 4> params;
  put_be32(params.data(), irq);
  this->command_(CMD_CLEAR_IRQ, params);
}

void LR1110::write_packet_params_(uint8_t length) {
  const std::array<uint8_t, 6> params{static_cast<uint8_t>(this->preamble_size_ >> 8),
                                      static_cast<uint8_t>(this->preamble_size_),
                                      0,  // explicit header
                                      length,
                                      static_cast<uint8_t>(this->crc_enable_),
                                      0};  // standard IQ
  this->command_(CMD_SET_PACKET_PARAMS, params);
}

void LR1110::setup() {
  this->busy_pin_->setup();
  setup_wake_interrupt(this->irq_pin_, this, gpio::INTERRUPT_RISING_EDGE);
  this->spi_setup();
  if (const LogString *error = this->configure_(); error != nullptr) {
    this->mark_failed(error);
    return;
  }
  this->resume_();
}

const LogString *LR1110::configure_() {
  this->command_ok_ = true;
  this->asleep_ = false;
  pulse_reset(this->rst_pin_, {.low_ms = 10, .high_after_ms = 5});
  if (!this->wait_while_busy_(BOOT_TIMEOUT_MS))
    return LOG_STR("Radio stays busy after reset");

  std::array<uint8_t, 4> version{};
  this->query_(CMD_GET_VERSION, {}, version);
  if (!this->command_ok_)
    return LOG_STR("No answer from the radio");
  this->hardware_version_ = version[0];
  this->firmware_version_ = encode_uint16(version[2], version[3]);
  if (version[1] != DEVICE_LR1110) {
    ESP_LOGE(TAG, "Device type 0x%02X", version[1]);
    return LOG_STR("Not an LR1110");
  }

  this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  if (this->tcxo_delay_steps_ != 0) {
    this->command_(CMD_SET_TCXO_MODE,
                   std::array<uint8_t, 4>{this->tcxo_voltage_, static_cast<uint8_t>(this->tcxo_delay_steps_ >> 16),
                                          static_cast<uint8_t>(this->tcxo_delay_steps_ >> 8),
                                          static_cast<uint8_t>(this->tcxo_delay_steps_)});
  }
  // Holds the interrupt and antenna switch outputs during sleep; otherwise they float
  if (this->firmware_version_ >= MIN_FIRMWARE_DRIVE_DIO)
    this->command_(CMD_DRIVE_DIO_IN_SLEEP, std::array<uint8_t, 1>{1});
  // The radio looked for a crystal at power on, which a board with a TCXO reports as an error
  this->command_(CMD_CLEAR_ERRORS);
  this->command_(CMD_CALIBRATE, std::array{CALIBRATE_ALL});

  if (this->rf_switch_.enable != 0) {
    this->command_(CMD_SET_DIO_AS_RF_SWITCH,
                   std::array<uint8_t, 8>{this->rf_switch_.enable, this->rf_switch_.standby, this->rf_switch_.rx,
                                          this->rf_switch_.tx, this->rf_switch_.tx_hp,
                                          0,  // 2.4 GHz transmitter, not on the LR1110
                                          this->rf_switch_.gnss, this->rf_switch_.wifi});
  }

  this->command_(CMD_SET_PACKET_TYPE, std::array{PACKET_TYPE_LORA});
  std::array<uint8_t, 4> frequency;
  put_be32(frequency.data(), this->frequency_);
  this->command_(CMD_SET_RF_FREQUENCY, frequency);
  this->command_(CMD_SET_MODULATION_PARAMS, this->modulation_);
  this->command_(CMD_SET_LORA_SYNC_WORD, std::array{this->sync_word_});
  this->command_(CMD_SET_RX_BOOSTED, std::array{static_cast<uint8_t>(this->rx_boosted_gain_)});

  // The low power amplifier runs from the regulator, the high power one needs the battery voltage
  const bool high_power = this->pa_power_ > LOW_POWER_PA_MAX;
  this->command_(CMD_SET_PA_CONFIG,
                 std::array<uint8_t, 4>{static_cast<uint8_t>(high_power), static_cast<uint8_t>(high_power), 0x04,
                                        static_cast<uint8_t>(high_power ? 0x07 : 0x00)});
  this->command_(CMD_SET_TX_PARAMS, std::array{static_cast<uint8_t>(this->pa_power_), RAMP_48_US});

  std::array<uint8_t, 8> irq_params{};
  put_be32(irq_params.data(), IRQ_USED);
  this->command_(CMD_SET_DIO_IRQ_PARAMS, irq_params);

  if (const LogString *error = this->check_errors_(0); error != nullptr)
    return error;
  // Last, so that its command error cannot be taken for that of another command.
  // 4 MHz around the frequency, rounded outwards
  this->command_(CMD_CALIBRATE_IMAGE,
                 std::array<uint8_t, 2>{static_cast<uint8_t>(this->frequency_ / IMAGE_CALIBRATION_STEP - 1),
                                        static_cast<uint8_t>(this->frequency_ / IMAGE_CALIBRATION_STEP + 2)});
  // Some radios always fail this in some bands, and work without it
  return this->check_errors_(ERROR_IMAGE_CALIBRATION);
}

const LogString *LR1110::check_errors_(uint16_t tolerated) {
  std::array<uint8_t, 2> errors{};
  this->query_(CMD_GET_ERRORS, {}, errors);
  const uint32_t irq = this->read_irq_();
  this->clear_irq_(IRQ_ALL);
  if (!this->command_ok_)
    return LOG_STR("Radio stays busy during configuration");
  const uint16_t error_bits = encode_uint16(errors[0], errors[1]);
  // A tolerated error also explains the command error
  if ((error_bits & ~tolerated) != 0 || (error_bits == 0 && (irq & IRQ_COMMAND_ERROR) != 0)) {
    ESP_LOGE(TAG, "Radio errors 0x%04X, interrupts 0x%08" PRIX32, error_bits, irq);
    return LOG_STR("Radio rejected the configuration");
  }
  if (error_bits != 0) {
    ESP_LOGW(TAG, "Image calibration failed; signals on other frequencies may disturb reception more");
    this->command_(CMD_CLEAR_ERRORS);
  }
  return nullptr;
}

void LR1110::start_receive_() {
  this->write_packet_params_(LR1110_MAX_PACKET_SIZE);
  this->clear_irq_(IRQ_ALL);
  // No timeout, and keep listening after a packet
  this->command_(CMD_SET_RX, std::array<uint8_t, 3>{0xFF, 0xFF, 0xFF});
}

void LR1110::resume_() {
  if (this->rx_start_) {
    this->start_receive_();
  } else {
    this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  }
  if (this->status_comm_result(this->command_ok_)) {
    this->cancel_interval(RECONFIGURE_INTERVAL_ID);
    return;
  }
  // Nothing else would bring a node back that only listens
  this->set_interval(RECONFIGURE_INTERVAL_ID, RECONFIGURE_INTERVAL_MS, [this]() {
    // Kept false after a failure, so that no action takes the radio for a working one
    this->command_ok_ = this->configure_() == nullptr;
    if (this->command_ok_)
      this->resume_();
  });
}

void LR1110::loop() {
  // The interrupt wakes the loop again, also when it comes right after this check
  if (!this->command_ok_ || this->asleep_ || !this->irq_pin_->digital_read()) {
    this->disable_loop();
    return;
  }
  const uint32_t irq = this->read_irq_();
  if ((irq & IRQ_RX_DONE) != 0 && (irq & (IRQ_CRC_ERROR | IRQ_HEADER_ERROR)) == 0) {
    this->read_packet_();
    return;
  }
  if ((irq & (IRQ_CRC_ERROR | IRQ_HEADER_ERROR)) != 0) {
    ESP_LOGD(TAG, "Damaged packet dropped");
  }
  this->clear_irq_(irq);
  if ((irq & (IRQ_COMMAND_ERROR | IRQ_ERROR)) != 0) {
    ESP_LOGW(TAG, "Radio error, interrupts 0x%08" PRIX32, irq);
    this->command_ok_ = false;
  }
  const bool header_error = (irq & IRQ_HEADER_ERROR) != 0;
  if (header_error) {
    // MeshCore's driver does this too: the next packets may otherwise be read from the wrong place
    this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  }
  if (header_error || !this->command_ok_)
    this->resume_();
}

void LR1110::read_packet_() {
  std::array<uint8_t, 2> buffer_status{};
  std::array<uint8_t, 3> packet_status{};
  this->query_(CMD_GET_RX_BUFFER_STATUS, {}, buffer_status);
  this->query_(CMD_GET_PACKET_STATUS, {}, packet_status);
  const uint8_t length = buffer_status[0];
  // The start of the packet moves on with every packet received
  this->query_(CMD_READ_BUFFER, std::array{buffer_status[1], length}, std::span(this->packet_).first(length));
  this->clear_irq_(IRQ_ALL);
  if (!this->command_ok_) {
    this->resume_();
    return;
  }
  this->status_clear_warning();

  const float rssi = packet_status[0] / -2.0f;
  const float snr = static_cast<int8_t>(packet_status[1]) / 4.0f;
  ESP_LOGV(TAG, "Received %u bytes, RSSI %.1f dBm, SNR %.1f dB", length, rssi, snr);
#ifdef USE_LR1110_PACKET_TRIGGER
  // The automation may send: that leaves the buffer alone, so the packet stays valid
  if (this->on_packet_ != nullptr)
    this->on_packet_(ByteView(this->packet_.data(), length), rssi, snr);
#endif
}

LR1110Error LR1110::transmit_packet(const uint8_t *data, size_t len) {
  LR1110Error result = LR1110Error::LR1110_ERROR_NONE;
  if (len == 0 || len > LR1110_MAX_PACKET_SIZE) {
    result = LR1110Error::LR1110_ERROR_INVALID_LENGTH;
  } else if (!this->is_ready() || !this->command_ok_) {
    result = LR1110Error::LR1110_ERROR_NOT_READY;
  } else if (!this->asleep_ && this->irq_pin_->digital_read()) {
    // A received packet waits for loop(), and sending would overwrite it
    result = LR1110Error::LR1110_ERROR_BUSY;
  }
  if (result != LR1110Error::LR1110_ERROR_NONE) {
    ESP_LOGW(TAG, "Packet not sent: %s", LOG_STR_ARG(LR1110ErrorStrings::get_log_str(static_cast<uint8_t>(result))));
    return result;
  }

  this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  this->write_packet_params_(len);
  this->command_(CMD_WRITE_BUFFER, {}, {data, len});
  this->clear_irq_(IRQ_ALL);
  // Semtech's fix for too much power in the neighbouring channels: clear bit 30 of 0x00F30054 before each send
  this->command_(CMD_WRITE_REGISTER_MASK,
                 std::array<uint8_t, 12>{0x00, 0xF3, 0x00, 0x54, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  // The radio stops by itself after this time, in steps of 1/32768 s
  const uint32_t steps = static_cast<uint32_t>(static_cast<uint64_t>(this->transmit_timeout_ms_) * 32768 / 1000);
  this->command_(CMD_SET_TX, std::array<uint8_t, 3>{static_cast<uint8_t>(steps >> 16), static_cast<uint8_t>(steps >> 8),
                                                    static_cast<uint8_t>(steps)});

  const uint32_t start = millis();
  while (this->command_ok_ && !this->irq_pin_->digital_read()) {
    if (millis() - start > this->transmit_timeout_ms_ + this->busy_timeout_ms_())
      break;
    App.feed_wdt();
  }
  const uint32_t irq = this->read_irq_();
  if (!this->command_ok_ || (irq & (IRQ_COMMAND_ERROR | IRQ_ERROR)) != 0) {
    result = LR1110Error::LR1110_ERROR_COMMAND;
    this->command_ok_ = false;
  } else if ((irq & IRQ_TX_DONE) == 0) {
    result = LR1110Error::LR1110_ERROR_TIMEOUT;
    this->command_ok_ = false;
  }
  if (result != LR1110Error::LR1110_ERROR_NONE) {
    ESP_LOGW(TAG, "Packet not sent: %s, interrupts 0x%08" PRIX32,
             LOG_STR_ARG(LR1110ErrorStrings::get_log_str(static_cast<uint8_t>(result))), irq);
  } else {
    ESP_LOGV(TAG, "Sent %zu bytes in %" PRIu32 " ms", len, millis() - start);
  }
  // Left set, it would make the next send report a busy radio
  this->clear_irq_(IRQ_ALL);
  this->resume_();
  return result;
}

bool LR1110::mode_change_allowed_() {
  if (this->is_ready() && this->command_ok_)
    return true;
  ESP_LOGW(TAG, "Radio not ready, mode change ignored");
  return false;
}

void LR1110::set_mode_rx() {
  if (!this->mode_change_allowed_())
    return;
  this->rx_start_ = true;
  this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  this->resume_();
}

void LR1110::set_mode_standby() {
  if (!this->mode_change_allowed_())
    return;
  this->rx_start_ = false;
  this->resume_();
}

void LR1110::set_mode_sleep() {
  if (!this->mode_change_allowed_())
    return;
  this->rx_start_ = false;
  this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  this->clear_irq_(IRQ_ALL);
  this->command_(CMD_SET_SLEEP, std::array<uint8_t, 5>{SLEEP_KEEP_CONFIGURATION, 0, 0, 0, 0});
  if (!this->command_ok_) {
    this->resume_();
    return;
  }
  this->asleep_ = true;
}

void LR1110::on_powerdown() {
  // The radio keeps its supply when the microcontroller switches off
  if (this->is_ready() && this->command_ok_ && !this->asleep_)
    this->set_mode_sleep();
}

void LR1110::dump_config() {
  ESP_LOGCONFIG(TAG,
                "LR1110:\n"
                "  Hardware version: 0x%02X\n"
                "  Firmware version: 0x%04X\n"
                "  Frequency: %" PRIu32 " Hz\n"
                "  Spreading factor: %u\n"
                "  Sync word: 0x%02X\n"
                "  Power: %d dBm\n"
                "  CRC: %s\n"
                "  Boosted receive gain: %s\n"
                "  Longest send time: %" PRIu32 " ms",
                this->hardware_version_, this->firmware_version_, this->frequency_, this->modulation_[0],
                this->sync_word_, this->pa_power_, ONOFF(this->crc_enable_), ONOFF(this->rx_boosted_gain_),
                this->transmit_timeout_ms_);
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_PIN("  BUSY Pin: ", this->busy_pin_);
  LOG_PIN("  IRQ Pin: ", this->irq_pin_);
  LOG_PIN("  RST Pin: ", this->rst_pin_);
}

}  // namespace esphome::lr1110
