#include "cmt2300a.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <cinttypes>
#include <cmath>

namespace esphome::cmt2300a {

ESPHOME_LOG_TAG(TAG, "cmt2300a");
// As packet_interface/radio_link.py assumes
static constexpr uint32_t TRANSMIT_TIMEOUT_MS = 4000;
static constexpr uint32_t MODE_TIMEOUT_MS = 10;
static constexpr uint32_t RESET_TIME_MS = 20;
static constexpr uint32_t CHECK_INTERVAL_MS = 1000;
static constexpr int RSSI_OFFSET = 128;

// Indexed by CMT2300AError
PROGMEM_STRING_TABLE(CMT2300AErrorStrings, "none", "timeout", "invalid parameters", "radio not ready", "radio busy");

// Not a constant: on the ESP8266, LOG_STR() only works inside a function
static const LogString *set_mode_failure() { return LOG_STR("Set mode failure"); }

static CMT2300ACommand command_for(CMT2300AModeStatus mode) {
  switch (mode) {
    case MODE_SLEEP:
      return COMMAND_SLEEP;
    case MODE_RX:
      return COMMAND_RX;
    case MODE_TX:
      return COMMAND_TX;
    default:
      return COMMAND_STANDBY;
  }
}

void CMT2300A::setup() {
  // Before configure_(), which reads it
  this->interrupt_pin_->setup();
  this->bus_setup_();

  const LogString *reason = this->configure_();
  if (!this->setup_check(reason == nullptr, reason)) {
    return;
  }
  // After the radio is known to work: core keeps a loop request from a failed component pending for good
  attach_wake_interrupt(this->interrupt_pin_, this, gpio::INTERRUPT_RISING_EDGE);
  this->set_interval(CHECK_INTERVAL_MS, [this]() { this->check_radio_(); });
}

const LogString *CMT2300A::configure_() {
  this->write_register_(REG_SOFT_RESET, 0xFF);
  delay(RESET_TIME_MS);
  if (!this->set_mode_(MODE_STANDBY)) {
    return LOG_STR("No response from the radio");
  }
  const uint8_t status = this->read_register_(REG_MODE_STATUS);
  this->write_register_(REG_MODE_STATUS, (status & ~RESET_PIN_ENABLE) | CONFIG_RETAIN);

  for (uint8_t reg = 0; reg < CONFIG_SIZE; reg++) {
    this->write_register_(reg, progmem_read_byte(&this->registers_[reg]));
  }
  for (uint8_t reg = 0; reg < CONFIG_SIZE; reg++) {
    const uint8_t expected = progmem_read_byte(&this->registers_[reg]);
    const uint8_t value = this->read_register_(reg);
    if (value != expected) {
      ESP_LOGE(TAG, "Register 0x%02X is 0x%02X, expected 0x%02X", reg, value, expected);
      return LOG_STR("Registers not written");
    }
  }
  // The chip takes the configuration over when it leaves sleep
  if (!this->set_mode_(MODE_SLEEP) || !this->set_mode_(MODE_STANDBY)) {
    return set_mode_failure();
  }

  this->write_register_(REG_ENABLE_CONTROL, this->read_register_(REG_ENABLE_CONTROL) | UNLOCK_STOP_ENABLE);
  this->write_register_(REG_IO_SELECT, GPIO2_INT1 | GPIO3_INT2);
  if (!this->is_interrupt_pin_connected_()) {
    return LOG_STR("irq_pin must be connected to GPIO2 or GPIO3 of the radio");
  }
  this->write_register_(REG_INT_ENABLE, INT_ENABLE_USED);
  if (!this->enter_idle_mode_()) {
    return set_mode_failure();
  }
  this->configured_ = true;
  return nullptr;
}

bool CMT2300A::is_interrupt_pin_connected_() {
  // No interrupt is active in standby, so the pin follows the polarity
  for (const bool level : {false, true, false}) {
    this->set_interrupt_(INT_SOURCE_RX_ACTIVE, level);
    if (this->interrupt_pin_->digital_read() != level) {
      return false;
    }
  }
  return true;
}

void CMT2300A::fail_(const LogString *reason) {
  this->configured_ = false;
  this->status_set_warning(reason);
}

void CMT2300A::check_radio_() {
  // The chip also leaves receive mode when its synthesizer loses lock, and does not go back by itself. While a packet
  // waits, a send may have left it in standby.
  if (this->configured_ && (!this->has_settings_() ||
                            (this->is_listening_() && !this->is_packet_waiting_() && this->read_mode_() != MODE_RX))) {
    ESP_LOGW(TAG, "Radio was reset or stopped receiving, configuring it again");
    this->configured_ = false;
  }
  if (!this->configured_) {
    const LogString *reason = this->configure_();
    this->status_comm_result(reason == nullptr, reason);
  }
  // In case its interrupt was missed
  if (this->is_packet_waiting_()) {
    this->enable_loop();
  }
}

bool CMT2300A::set_mode_(CMT2300AModeStatus mode) {
  this->write_register_(REG_MODE_CONTROL, command_for(mode));
  const uint32_t start = millis();
  while (this->read_mode_() != mode) {
    if (millis() - start > MODE_TIMEOUT_MS) {
      return this->read_mode_() == mode;  // Something else may have taken the time
    }
  }
  return true;
}

bool CMT2300A::enter_idle_mode_() {
  // Via standby, which ends a send and is the only mode to set up the FIFO and the flags in
  if (!this->set_mode_(MODE_STANDBY)) {
    return false;
  }
  if (this->idle_mode_ == MODE_RX) {
    this->prepare_packet_(INT_SOURCE_PACKET_DONE, FIFO_MERGE, FIFO_CLEAR_RX);
  }
  return this->set_mode_(this->idle_mode_);
}

void CMT2300A::change_mode_(CMT2300AModeStatus mode) {
  const bool changed = mode != this->idle_mode_;
  this->idle_mode_ = mode;
  if (!this->configured_) {
    ESP_LOGW(TAG, "Radio not ready");
    return;
  }
  // Entering receive mode again would drop a packet that is waiting to be read
  if (changed && !this->enter_idle_mode_()) {
    this->fail_(set_mode_failure());
  }
}

void CMT2300A::set_interrupt_(CMT2300AIntSource source, bool active_low) {
  // Always both: the interrupt pin is connected to GPIO2, which carries INT1, or to GPIO3, which carries INT2
  this->write_register_(REG_INT1_CONTROL, source | (active_low ? INT_ACTIVE_LOW : 0));
  this->write_register_(REG_INT2_CONTROL, source);
}

void CMT2300A::prepare_packet_(CMT2300AIntSource source, uint8_t fifo_control, CMT2300AFifoClear fifo_clear) {
  this->set_interrupt_(source);
  this->write_register_(REG_INT_CLEAR1, 0xFF);
  this->write_register_(REG_INT_CLEAR2, 0xFF);
  this->write_register_(REG_FIFO_CONTROL, fifo_control);
  this->clear_fifo_(fifo_clear);
}

void CMT2300A::loop() {
  // The interrupt and check_radio_() wake the loop
  this->disable_loop();
  if (this->is_packet_waiting_()) {
    this->receive_();
  }
}

void CMT2300A::receive_() {
  // In standby no other packet can change the FIFO
  if (!this->set_mode_(MODE_STANDBY)) {
    this->fail_(set_mode_failure());
    return;
  }
  const float rssi = this->read_register_(REG_RSSI_DBM) - RSSI_OFFSET;
  uint8_t packet[CMT2300A_MAX_PACKET_SIZE];
  const uint8_t length = this->read_packet_(packet);
  const bool has_more = length != 0 && this->has_fifo_data_();
  // Before the callbacks run: the next packet can follow within milliseconds, and a callback may send
  if (!this->enter_idle_mode_()) {
    this->fail_(set_mode_failure());
  }
  if (length == 0) {
    ESP_LOGV(TAG, "Dropped a packet with a wrong CRC or length");
    return;
  }
  if (has_more) {
    // It may be incomplete, and CRC_OK can be from the first one
    ESP_LOGD(TAG, "Dropped a packet that came before the last one was read");
  }
#ifdef CMT2300A_PACKET_CALLBACK_COUNT
  this->packet_callback_.call(ByteView(packet, length), rssi, NAN);
#endif
}

uint8_t CMT2300A::read_packet_(uint8_t *packet) {
  // A packet with a wrong CRC empties the FIFO, but leaves the CRC_OK of an earlier one set
  if (!this->has_fifo_data_() || (this->crc_enable_ && (this->read_register_(REG_INT_FLAGS) & INT_CRC_OK) == 0)) {
    return 0;
  }
  uint8_t length = this->payload_length_;
  if (length == 0) {
    this->read_fifo_(&length, 1);
  }
  if (length == 0 || length > CMT2300A_MAX_PACKET_SIZE) {
    return 0;
  }
  this->read_fifo_(packet, length - 1);
  // CRC_OK can be from an earlier packet while only a part of this one is here
  if (!this->has_fifo_data_()) {
    return 0;
  }
  this->read_fifo_(&packet[length - 1], 1);
  return length;
}

CMT2300AError CMT2300A::transmit_packet(const uint8_t *data, size_t len) {
  CMT2300AError result = this->start_transmit_(data, len);
  if (result == CMT2300AError::CMT2300A_ERROR_NONE) {
    result = this->finish_transmit_();
  }
  // BUSY: a received packet that is waiting to be read has the radio; not a fault
  if (result == CMT2300AError::CMT2300A_ERROR_BUSY) {
    ESP_LOGD(TAG, "Packet send failed: %s", LOG_STR_ARG(CMT2300AErrorStrings::get_log_str(result)));
  } else if (result != CMT2300AError::CMT2300A_ERROR_NONE) {
    ESP_LOGW(TAG, "Packet send failed: %s", LOG_STR_ARG(CMT2300AErrorStrings::get_log_str(result)));
  }
  return result;
}

CMT2300AError CMT2300A::start_transmit_(const uint8_t *data, size_t len) {
  if (!this->configured_) {
    return CMT2300AError::CMT2300A_ERROR_NOT_READY;
  }
  if (this->pa_power_ == NO_PA_POWER) {
    ESP_LOGE(TAG, "Sending needs 'pa_power', which has no default with these radio settings");
    return CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS;
  }
  if (len == 0 || len > CMT2300A_MAX_PACKET_SIZE) {
    return CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS;
  }
  if (this->payload_length_ != 0 && this->payload_length_ != len) {
    ESP_LOGE(TAG, "Packet has %zu bytes, but 'payload_length' is %u", len, this->payload_length_);
    return CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS;
  }
  if (!this->has_settings_()) {
    this->fail_(LOG_STR("Radio was reset"));
    return CMT2300AError::CMT2300A_ERROR_NOT_READY;
  }
  if (!this->set_mode_(MODE_STANDBY)) {
    this->fail_(set_mode_failure());
    return CMT2300AError::CMT2300A_ERROR_NOT_READY;
  }
  // Only in standby, as a packet can still be received on the way there. loop() reads it and ends the standby.
  if (this->is_packet_waiting_()) {
    return CMT2300AError::CMT2300A_ERROR_BUSY;
  }
  this->prepare_packet_(INT_SOURCE_TX_DONE, FIFO_SPI_WRITE | FIFO_MERGE | FIFO_FOR_TX, FIFO_CLEAR_TX);
  if (this->payload_length_ == 0) {
    // The chip sends this as the length byte, so the FIFO only gets the data
    this->write_register_(REG_PAYLOAD_LENGTH, len);
  }
  this->write_fifo_(data, len);
  // A short packet can be sent before the mode is read
  if (!this->set_mode_(MODE_TX) && !this->interrupt_pin_->digital_read()) {
    this->fail_(set_mode_failure());
    return CMT2300AError::CMT2300A_ERROR_NOT_READY;
  }
  return CMT2300AError::CMT2300A_ERROR_NONE;
}

CMT2300AError CMT2300A::finish_transmit_() {
  const uint32_t start = millis();
  while (!this->interrupt_pin_->digital_read() && millis() - start < TRANSMIT_TIMEOUT_MS) {
    App.feed_wdt();
    delay(1);  // The WiFi of an ESP8266 only runs meanwhile
  }
  const bool sent = this->interrupt_pin_->digital_read();
  this->idle_mode_ = this->start_mode_;
  if (!this->enter_idle_mode_()) {
    this->fail_(set_mode_failure());
  } else if (!sent) {
    this->fail_(LOG_STR("Send timeout"));
  }
  return sent ? CMT2300AError::CMT2300A_ERROR_NONE : CMT2300AError::CMT2300A_ERROR_TIMEOUT;
}

void CMT2300A::dump_config() {
  ESP_LOGCONFIG(TAG, "CMT2300A:");
  LOG_PIN("  CS Pin: ", this->register_device_.get_cs_pin());
  LOG_PIN("  FIFO CS Pin: ", this->fifo_device_.get_cs_pin());
  LOG_PIN("  IRQ Pin: ", this->interrupt_pin_);
  ESP_LOGCONFIG(TAG,
                "  Frequency: %" PRIu32 " Hz\n"
                "  Bitrate: %" PRIu32 " b/s\n"
                "  Deviation: %" PRIu32 " Hz\n"
                "  CRC Enable: %s\n"
                "  Rx Start: %s",
                this->frequency_, this->bitrate_, this->deviation_, TRUEFALSE(this->crc_enable_),
                TRUEFALSE(this->start_mode_ == MODE_RX));
  if (this->pa_power_ == NO_PA_POWER) {
    ESP_LOGCONFIG(TAG, "  PA Power: not set, receive only");
  } else {
    ESP_LOGCONFIG(TAG, "  PA Power: %d dBm", this->pa_power_);
  }
  if (this->payload_length_ != 0) {
    ESP_LOGCONFIG(TAG, "  Payload Length: %u", this->payload_length_);
  }
}

}  // namespace esphome::cmt2300a
