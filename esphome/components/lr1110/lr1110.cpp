#include "lr1110.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <algorithm>
#include <cinttypes>
#include <cstring>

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
static constexpr uint32_t IRQ_FAILED = IRQ_COMMAND_ERROR | IRQ_ERROR;
static constexpr uint32_t IRQ_DAMAGED = IRQ_CRC_ERROR | IRQ_HEADER_ERROR;

static constexpr uint16_t ERROR_IMAGE_CALIBRATION = 1U << 4;

static constexpr uint8_t DEVICE_LR1110 = 0x01;
static constexpr uint8_t PACKET_TYPE_LORA = 0x02;
static constexpr uint8_t CALIBRATE_ALL = 0x3F;
static constexpr uint8_t STANDBY_RC = 0x00;
static constexpr uint8_t SLEEP_KEEP_CONFIGURATION = 0x01;
// Command status in bits 3:1 of Stat1; below CMD_OK the radio rejected the command
static constexpr uint8_t STAT1_CMD_OK = 2;
static constexpr uint16_t MIN_FIRMWARE_DRIVE_DIO = 0x0306;
static constexpr uint8_t RAMP_48_US = 0x02;
static constexpr int8_t LOW_POWER_PA_MAX = 14;
static constexpr uint32_t IMAGE_CALIBRATION_STEP = 4000000;

static constexpr uint32_t BOOT_TIMEOUT_MS = 500;
static constexpr uint32_t BUSY_TIMEOUT_MS = 100;
static constexpr uint32_t RECONFIGURE_INTERVAL_ID = 0;
static constexpr uint32_t RECONFIGURE_INTERVAL_MS = 5000;
static constexpr uint32_t RX_CHECK_TIMEOUT_ID = 1;
// How often the receive check looks again while a newer SET_RX keeps the radio busy
static constexpr uint32_t RX_CHECK_RETRY_MS = 20;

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
  if (!params.empty())
    this->write_array(params.data(), params.size());
  if (!data.empty())
    this->write_array(data.data(), data.size());
  this->deselect_();
}

void LR1110::query_(uint16_t opcode, std::span<const uint8_t> params, std::span<uint8_t> response) {
  this->command_(opcode, params);
  if (!this->select_())
    return;
  const uint8_t stat1 = this->transfer_byte(0);
  this->read_zeros_(response);
  if (((stat1 >> 1) & 0x07) < STAT1_CMD_OK)
    this->command_ok_ = false;
}

void LR1110::read_zeros_(std::span<uint8_t> response) {
  // The radio takes anything but zeros sent during a read as a command
  std::memset(response.data(), 0, response.size());
  this->transfer_array(response.data(), response.size());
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
  // Bytes 2 and 5 stay 0: explicit header, standard IQ
  std::array<uint8_t, 6> params{};
  put_be16(params.data(), this->preamble_size_);
  params[3] = length;
  params[4] = static_cast<uint8_t>(this->crc_enable_);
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
    std::array<uint8_t, 4> tcxo{this->tcxo_voltage_};
    put_be24(tcxo.data() + 1, this->tcxo_delay_steps_);
    this->command_(CMD_SET_TCXO_MODE, tcxo);
  }
  // Holds the interrupt and antenna switch outputs during sleep; otherwise they float
  if (this->firmware_version_ >= MIN_FIRMWARE_DRIVE_DIO)
    this->command_(CMD_DRIVE_DIO_IN_SLEEP, std::array<uint8_t, 1>{1});
  // The radio looked for a crystal at power on, which a board with a TCXO reports as an error
  this->command_(CMD_CLEAR_ERRORS);
  this->command_(CMD_CALIBRATE, std::array{CALIBRATE_ALL});

  // The first byte enables the outputs used as a switch
  if (this->rf_switch_[0] != 0)
    this->command_(CMD_SET_DIO_AS_RF_SWITCH, this->rf_switch_);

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

  if (const LogString *error = this->check_errors_(false); error != nullptr)
    return error;
  // Last, so that its command error cannot be taken for that of another command.
  // 4 MHz around the frequency, rounded outwards
  this->command_(CMD_CALIBRATE_IMAGE,
                 std::array<uint8_t, 2>{static_cast<uint8_t>(this->frequency_ / IMAGE_CALIBRATION_STEP - 1),
                                        static_cast<uint8_t>(this->frequency_ / IMAGE_CALIBRATION_STEP + 2)});
  // Some radios always fail this in some bands, and work without it
  return this->check_errors_(true);
}

const LogString *LR1110::check_errors_(bool after_image_calibration) {
  const uint16_t tolerated = after_image_calibration ? ERROR_IMAGE_CALIBRATION : 0;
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

void LR1110::resume_() {
  this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  // Left set, an interrupt would make the next send report a busy radio
  this->clear_irq_(IRQ_ALL);
  if (this->mode_ == LR1110Mode::LR1110_MODE_RX) {
    this->write_packet_params_(LR1110_MAX_PACKET_SIZE);
    // No timeout, and keep listening after a packet
    this->command_(CMD_SET_RX, std::array<uint8_t, 3>{0xFF, 0xFF, 0xFF});
    if (this->command_ok_) {
      // The radio stays busy until the TCXO runs, so it is checked later instead of waiting here. A check that
      // already waits reads the flags of this SET_RX too, as they were cleared above; restarting it would let
      // calls that keep coming put it off for good.
      if (!this->rx_check_waiting_) {
        this->rx_check_waiting_ = true;
        this->rx_check_start_ = millis();
        this->schedule_rx_check_(this->busy_timeout_ms_());
      }
      return;
    }
  } else if (this->mode_ == LR1110Mode::LR1110_MODE_SLEEP) {
    this->command_(CMD_SET_SLEEP, std::array<uint8_t, 5>{SLEEP_KEEP_CONFIGURATION, 0, 0, 0, 0});
  }
  // A check still waiting would wake a sleeping radio, and the result below already covers it
  this->cancel_timeout(RX_CHECK_TIMEOUT_ID);
  this->rx_check_waiting_ = false;
  this->finish_resume_();
}

void LR1110::schedule_rx_check_(uint32_t delay_ms) {
  this->set_timeout(RX_CHECK_TIMEOUT_ID, delay_ms, [this]() { this->check_rx_(); });
}

void LR1110::check_rx_() {
  // A newer SET_RX may still be starting the TCXO: look again soon instead of blocking the loop, for as long as
  // that start takes. Limited by time, as calls that each wait for BUSY can make every try a long loop turn.
  // After that the check waits for BUSY as any command does, so a radio that stays busy still starts the recovery.
  const uint16_t elapsed = static_cast<uint16_t>(millis()) - this->rx_check_start_;
  if (elapsed < this->busy_timeout_ms_() + this->tcxo_delay_steps_ / 32 + RX_CHECK_RETRY_MS &&
      this->busy_pin_->digital_read()) {
    this->schedule_rx_check_(RX_CHECK_RETRY_MS);
    return;
  }
  this->rx_check_waiting_ = false;
  // A radio that reset by itself lost its configuration and refuses SET_RX; no interrupt would tell
  if ((this->read_irq_() & IRQ_COMMAND_ERROR) != 0)
    this->command_ok_ = false;
  this->finish_resume_();
}

void LR1110::finish_resume_() {
  if (this->command_ok_) {
    // Before the warning clears: a logger callback may send, and schedule a new recovery
    this->asleep_ = this->mode_ == LR1110Mode::LR1110_MODE_SLEEP;
    this->cancel_interval(RECONFIGURE_INTERVAL_ID);
    this->status_comm_result(true);
    return;
  }
  // The warning is set exactly while the recovery runs; restarting it would retry sooner than its interval
  if (this->status_has_warning())
    return;
  this->status_comm_result(false);
  // Nothing else would bring a node back that only listens
  this->set_interval(RECONFIGURE_INTERVAL_ID, RECONFIGURE_INTERVAL_MS, [this]() {
    const LogString *error = this->configure_();
    // Kept false after a failure, so that no action takes the radio for a working one
    this->command_ok_ = error == nullptr;
    if (error != nullptr) {
      ESP_LOGD(TAG, "Recovery failed: %s", LOG_STR_ARG(error));
      return;
    }
    this->resume_();
  });
}

void LR1110::loop() {
  // The interrupt wakes the loop again, also when it comes right after this check
  if (!this->command_ok_ || this->asleep_ || !this->irq_pin_->digital_read()) {
    this->disable_loop();
    return;
  }
  this->service_irq_();
}

void LR1110::service_irq_() {
  // A failed read gives no flags and starts the recovery below
  const uint32_t irq = this->read_irq_();
  // An error that came with the packet is left to the recovery
  if ((irq & IRQ_RX_DONE) != 0 && (irq & (IRQ_DAMAGED | IRQ_FAILED)) == 0) {
    this->read_packet_();
    return;
  }
  this->clear_irq_(irq);
  if ((irq & IRQ_FAILED) != 0)
    this->command_ok_ = false;
  // After a header error MeshCore's driver restarts too: the next packets may otherwise be read from the wrong place
  if ((irq & IRQ_HEADER_ERROR) != 0 || !this->command_ok_)
    this->resume_();
  // Logged last: a logger callback may change the mode, and nothing here may undo that
  if ((irq & IRQ_DAMAGED) != 0) {
    ESP_LOGD(TAG, "Damaged packet dropped");
  }
  if ((irq & IRQ_FAILED) != 0) {
    ESP_LOGW(TAG, "Radio error, interrupts 0x%08" PRIX32, irq);
  }
}

void LR1110::read_packet_() {
  std::array<uint8_t, 2> buffer_status{};
  std::array<uint8_t, 3> packet_status{};
  this->query_(CMD_GET_RX_BUFFER_STATUS, {}, buffer_status);
  this->query_(CMD_GET_PACKET_STATUS, {}, packet_status);
  const uint8_t length = buffer_status[0];
  // Trigger arguments are only valid during the call, so the packet can stay on the stack
  alignas(4) std::array<uint8_t, LR1110_MAX_PACKET_SIZE> packet;
  // The start of the packet moves on with every packet received. A packet without payload is not read:
  // the radio may reject a read of no bytes
  if (length != 0)
    this->query_(CMD_READ_BUFFER, std::array{buffer_status[1], length}, std::span(packet).first(length));
  this->clear_irq_(IRQ_ALL);
  if (!this->command_ok_) {
    this->resume_();
    return;
  }

  const float rssi = packet_status[0] / -2.0f;
  const float snr = static_cast<int8_t>(packet_status[1]) / 4.0f;
  ESP_LOGV(TAG, "Received %u bytes, RSSI %.1f dBm, SNR %.1f dB", length, rssi, snr);
#ifdef USE_LR1110_PACKET_TRIGGER
  if (this->on_packet_ != nullptr)
    this->on_packet_(ByteView(packet.data(), length), rssi, snr);
#endif
}

LR1110Error LR1110::transmit_packet(const uint8_t *data, size_t len) {
  LR1110Error result = LR1110Error::LR1110_ERROR_NONE;
  if (len == 0 || len > LR1110_MAX_PACKET_SIZE) {
    result = LR1110Error::LR1110_ERROR_INVALID_LENGTH;
  } else if (!this->usable_()) {
    result = LR1110Error::LR1110_ERROR_NOT_READY;
  } else if (!this->asleep_ && !this->wait_while_busy_(this->busy_timeout_ms_())) {
    // The commands below are then skipped without waiting again, and the send reports the failure
    this->command_ok_ = false;
  } else if (!this->asleep_ && this->irq_pin_->digital_read()) {
    // A received packet waits for loop(), and sending would overwrite it. BUSY first: the radio may still
    // be lowering the pin after the last clear.
    result = LR1110Error::LR1110_ERROR_BUSY;
  }
  if (result != LR1110Error::LR1110_ERROR_NONE) {
    ESP_LOGW(TAG, "Packet not sent: %s", LOG_STR_ARG(LR1110ErrorStrings::get_log_str(static_cast<uint8_t>(result))));
    return result;
  }

  // Sending wakes a sleeping radio, which then stays in standby
  if (this->mode_ == LR1110Mode::LR1110_MODE_SLEEP)
    this->mode_ = LR1110Mode::LR1110_MODE_STANDBY;
  this->command_(CMD_SET_STANDBY, std::array{STANDBY_RC});
  this->write_packet_params_(len);
  this->command_(CMD_WRITE_BUFFER, {}, {data, len});
  this->clear_irq_(IRQ_ALL);
  // Semtech's fix for too much power in the neighbouring channels: clear bit 30 of 0x00F30054 before each send
  this->command_(CMD_WRITE_REGISTER_MASK,
                 std::array<uint8_t, 12>{0x00, 0xF3, 0x00, 0x54, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  // The radio stops by itself after this time
  std::array<uint8_t, 3> timeout;
  put_be24(timeout.data(), this->transmit_timeout_steps_);
  this->command_(CMD_SET_TX, timeout);

  const uint32_t start = millis();
  const uint32_t wait_ms = this->transmit_timeout_ms_() + this->busy_timeout_ms_();
  while (this->command_ok_ && !this->irq_pin_->digital_read()) {
    if (millis() - start > wait_ms)
      break;
    App.feed_wdt();
    delay(1);
  }
  const uint32_t irq = this->read_irq_();
  if (!this->command_ok_ || (irq & IRQ_FAILED) != 0) {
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
  this->resume_();
  return result;
}

void LR1110::set_mode_(LR1110Mode mode) {
  // Kept before any check, so that the recovery brings the radio into this mode
  this->mode_ = mode;
  // A received packet that still waits for loop() would be lost when the interrupts are cleared
  if (this->usable_() && !this->asleep_ && this->irq_pin_->digital_read()) {
    this->service_irq_();
    // An on_packet reply wakes a sleeping radio into standby
    this->mode_ = mode;
  }
  if (!this->usable_()) {
    ESP_LOGW(TAG, "Radio not ready, mode set once it recovers");
    return;
  }
  this->resume_();
}

void LR1110::on_powerdown() {
  // The radio keeps its supply when the microcontroller switches off
  if (this->usable_() && !this->asleep_)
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
                this->transmit_timeout_ms_());
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_PIN("  BUSY Pin: ", this->busy_pin_);
  LOG_PIN("  IRQ Pin: ", this->irq_pin_);
  LOG_PIN("  RST Pin: ", this->rst_pin_);
}

}  // namespace esphome::lr1110
