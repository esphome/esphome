#include "cmt2300a.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <cinttypes>
#include <cmath>

namespace esphome::cmt2300a {

ESPHOME_LOG_TAG(TAG, "cmt2300a");
static constexpr uint32_t TRANSMIT_TIMEOUT_MS = 4000;
static constexpr uint32_t MODE_TIMEOUT_MS = 10;
static constexpr uint32_t RESET_TIME_MS = 20;
static constexpr uint32_t CONFIGURE_TIMEOUT_ID = 0;
static constexpr uint32_t CONFIGURE_RETRY_MS = 1000;
static constexpr uint32_t MODE_CHECK_INTERVAL_MS = 1000;
// Not in the datasheet: a byte written within about 10 us after the FIFO was cleared is lost
static constexpr uint32_t FIFO_CLEAR_US = 20;
static constexpr int RSSI_OFFSET = 128;

// Indexed by CMT2300AError
PROGMEM_STRING_TABLE(CMT2300AErrorStrings, "none", "timeout", "invalid parameters", "radio not ready", "radio busy");

static const LogString *set_mode_failure() { return LOG_STR("Set mode failure"); }

void CMT2300A::setup() {
  this->bus_.setup();

  const LogString *reason = this->configure_radio_();
  if (reason != nullptr) {
    this->mark_failed(reason);
    return;
  }
  // After the radio is known to work: core keeps a loop request from a failed component pending for good
  setup_wake_interrupt(this->interrupt_pin_, this, gpio::INTERRUPT_RISING_EDGE);
  this->set_interval(MODE_CHECK_INTERVAL_MS, [this]() { this->check_mode_(); });
}

void CMT2300A::configure_() {
  const LogString *reason = this->configure_radio_();
  if (reason != nullptr) {
    this->fail_(reason);
    return;
  }
  this->status_clear_warning();
  this->enable_loop();
}

void CMT2300A::fail_(const LogString *reason) {
  this->configured_ = false;
  this->receiving_ = false;
  this->set_timeout(CONFIGURE_TIMEOUT_ID, CONFIGURE_RETRY_MS, [this]() { this->configure_(); });
  this->status_set_warning(reason);
}

const LogString *CMT2300A::configure_radio_() {
  this->bus_.write_register(REG_SOFT_RESET, 0xFF);
  delay(RESET_TIME_MS);
  if (!this->set_mode_(COMMAND_STANDBY, MODE_STANDBY)) {
    return LOG_STR("No response from the radio");
  }
  const uint8_t status = this->bus_.read_register(REG_MODE_STATUS);
  this->bus_.write_register(REG_MODE_STATUS, (status & ~RESET_PIN_ENABLE) | CONFIG_RETAIN);

  for (uint8_t reg = 0; reg < CONFIG_SIZE; reg++) {
    this->bus_.write_register(reg, progmem_read_byte(&this->registers_[reg]));
  }
  for (uint8_t reg = 0; reg < CONFIG_SIZE; reg++) {
    const uint8_t expected = progmem_read_byte(&this->registers_[reg]);
    const uint8_t value = this->bus_.read_register(reg);
    if (value != expected) {
      ESP_LOGE(TAG, "Register 0x%02X is 0x%02X, expected 0x%02X", reg, value, expected);
      return LOG_STR("Registers not written");
    }
  }
  // The chip takes the configuration over when it leaves sleep
  if (!this->set_mode_(COMMAND_SLEEP, MODE_SLEEP) || !this->set_mode_(COMMAND_STANDBY, MODE_STANDBY)) {
    return set_mode_failure();
  }

  this->bus_.write_register(REG_ENABLE_CONTROL, this->bus_.read_register(REG_ENABLE_CONTROL) | UNLOCK_STOP_ENABLE);
  this->bus_.write_register(REG_IO_SELECT, GPIO2_INT1 | GPIO3_INT2);
  this->bus_.write_register(REG_INT_ENABLE, INT_PACKET_DONE | INT_CRC_OK | INT_SYNC_OK | INT_ENABLE_TX_DONE);
  this->configured_ = true;
  if (!this->restore_()) {
    this->configured_ = false;
    return set_mode_failure();
  }
  return nullptr;
}

bool CMT2300A::set_mode_(CMT2300ACommand command, CMT2300AModeStatus mode) {
  this->receiving_ = mode == MODE_RX;
  this->bus_.write_register(REG_MODE_CONTROL, command);
  const uint32_t start = millis();
  while ((this->bus_.read_register(REG_MODE_STATUS) & MODE_MASK) != mode) {
    if (millis() - start > MODE_TIMEOUT_MS) {
      return false;
    }
  }
  return true;
}

void CMT2300A::set_interrupt_source_(CMT2300AIntSource source) {
  // Both, so that either pin can be connected
  this->bus_.write_register(REG_INT1_CONTROL, source);
  this->bus_.write_register(REG_INT2_CONTROL, source);
  this->bus_.write_register(REG_INT_CLEAR1, 0xFF);
  this->bus_.write_register(REG_INT_CLEAR2, 0xFF);
}

bool CMT2300A::start_rx_() {
  // Via standby, as the FIFO and the flags can only be set up there
  if (!this->set_mode_(COMMAND_STANDBY, MODE_STANDBY)) {
    return false;
  }
  // Sending changes it, and it also limits the length of received packets
  this->bus_.write_register(REG_PAYLOAD_LENGTH, progmem_read_byte(&this->registers_[REG_PAYLOAD_LENGTH]));
  this->set_interrupt_source_(INT_SOURCE_PACKET_DONE);
  this->bus_.write_register(REG_FIFO_CONTROL, FIFO_MERGE);
  this->bus_.write_register(REG_FIFO_CLEAR, FIFO_CLEAR_RX);
  return this->set_mode_(COMMAND_RX, MODE_RX);
}

bool CMT2300A::restore_() {
  if (this->rx_start_) {
    return this->start_rx_();
  }
  return this->set_mode_(COMMAND_SLEEP, MODE_SLEEP);
}

// The radio leaves receive mode when its supply drops or its synthesizer loses lock, and does not go back by itself
void CMT2300A::check_mode_() {
  if (this->receiving_ && (this->bus_.read_register(REG_MODE_STATUS) & MODE_MASK) != MODE_RX) {
    ESP_LOGW(TAG, "Radio stopped receiving, configuring it again");
    this->configure_();
  }
}

void CMT2300A::loop() {
  // The interrupt and configure_() wake the loop
  this->disable_loop();
  if (this->receiving_ && this->interrupt_pin_->digital_read()) {
    this->receive_();
  }
}

void CMT2300A::receive_() {
  const bool crc_ok = (this->bus_.read_register(REG_INT_FLAGS) & INT_CRC_OK) != 0;
  const float rssi = this->bus_.read_register(REG_RSSI_DBM) - RSSI_OFFSET;
  uint8_t packet[CMT2300A_MAX_PACKET_SIZE];
  uint8_t length = 0;
  if (crc_ok || !this->crc_enable_) {
    length = this->payload_length_;
    if (length == 0) {
      this->bus_.read_fifo(&length, 1);
    }
    if (length > CMT2300A_MAX_PACKET_SIZE) {
      length = 0;
    }
    this->bus_.read_fifo(packet, length);
  }
  // Before the listeners run: the next packet can follow within milliseconds, and a listener may send
  if (!this->start_rx_()) {
    this->fail_(set_mode_failure());
  }
  if (length == 0) {
    ESP_LOGV(TAG, "Dropping packet with a wrong %s",
             crc_ok || !this->crc_enable_ ? LOG_STR_LITERAL("length") : LOG_STR_LITERAL("CRC"));
    return;
  }
#ifdef CMT2300A_LISTENER_COUNT
  for (auto &listener : this->listeners_) {
    listener->on_packet(std::span<const uint8_t>(packet, length), rssi, NAN);
  }
#endif
  this->packet_callback_.call(ByteView(packet, length), rssi, NAN);
}

#ifdef CMT2300A_LISTENER_COUNT
void CMT2300A::register_listener(CMT2300AListener *listener) {
  if (this->listeners_.size() == CMT2300A_LISTENER_COUNT) {
    ESP_LOGE(TAG, "Listener list full; call cmt2300a.request_listener_slot(radio_id) from the component's to_code");
    return;
  }
  this->listeners_.push_back(listener);
}
#endif

bool CMT2300A::is_receiving() {
  // Set from the sync word until the packet has been read
  return this->receiving_ && (this->bus_.read_register(REG_INT_FLAGS) & (INT_SYNC_OK | INT_PACKET_DONE)) != 0;
}

CMT2300AError CMT2300A::transmit_packet(const uint8_t *data, size_t len) {
  CMT2300AError result = this->start_transmit_(data, len);
  if (result == CMT2300AError::CMT2300A_ERROR_NONE) {
    const uint32_t start = millis();
    while (!this->interrupt_pin_->digital_read()) {
      if (millis() - start >= TRANSMIT_TIMEOUT_MS) {
        result = CMT2300AError::CMT2300A_ERROR_TIMEOUT;
        break;
      }
      App.feed_wdt();
    }
    // Also ends a send that did not finish
    if (!this->set_mode_(COMMAND_STANDBY, MODE_STANDBY) || !this->restore_()) {
      this->fail_(set_mode_failure());
    }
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
  if (!this->is_ready() || !this->configured_) {
    return CMT2300AError::CMT2300A_ERROR_NOT_READY;
  }
  if (!this->can_send_) {
    ESP_LOGE(TAG, "Sending needs 'pa_power'");
    return CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS;
  }
  if (data == nullptr || len == 0 || len > CMT2300A_MAX_PACKET_SIZE ||
      (this->payload_length_ != 0 && this->payload_length_ != len)) {
    return CMT2300AError::CMT2300A_ERROR_INVALID_PARAMS;
  }
  if (this->receiving_ && this->interrupt_pin_->digital_read()) {
    return CMT2300AError::CMT2300A_ERROR_BUSY;
  }
  if (!this->set_mode_(COMMAND_STANDBY, MODE_STANDBY)) {
    this->fail_(set_mode_failure());
    return CMT2300AError::CMT2300A_ERROR_NOT_READY;
  }
  this->set_interrupt_source_(INT_SOURCE_TX_DONE);
  this->bus_.write_register(REG_FIFO_CONTROL, FIFO_SPI_WRITE | FIFO_MERGE | FIFO_FOR_TX);
  this->bus_.write_register(REG_FIFO_CLEAR, FIFO_CLEAR_TX);
  delayMicroseconds(FIFO_CLEAR_US);
  if (this->payload_length_ == 0) {
    // The chip sends this as the length byte, so the FIFO only gets the data
    this->bus_.write_register(REG_PAYLOAD_LENGTH, len);
  }
  this->bus_.write_fifo(data, len);
  if (!this->set_mode_(COMMAND_TX, MODE_TX)) {
    this->fail_(set_mode_failure());
    return CMT2300AError::CMT2300A_ERROR_NOT_READY;
  }
  return CMT2300AError::CMT2300A_ERROR_NONE;
}

void CMT2300A::set_mode_rx() {
  if (this->configured_ && !this->start_rx_()) {
    this->fail_(set_mode_failure());
  }
}

void CMT2300A::set_mode_standby() {
  if (this->configured_ && !this->set_mode_(COMMAND_STANDBY, MODE_STANDBY)) {
    this->fail_(set_mode_failure());
  }
}

void CMT2300A::set_mode_sleep() {
  if (this->configured_ && !this->set_mode_(COMMAND_SLEEP, MODE_SLEEP)) {
    this->fail_(set_mode_failure());
  }
}

void CMT2300A::dump_config() {
  ESP_LOGCONFIG(TAG, "CMT2300A:");
  LOG_PIN("  CS Pin: ", this->bus_.get_registers().get_cs_pin());
  LOG_PIN("  FIFO CS Pin: ", this->bus_.get_fifo().get_cs_pin());
  LOG_PIN("  Interrupt Pin: ", this->interrupt_pin_);
  ESP_LOGCONFIG(TAG,
                "  Frequency: %" PRIu32 " Hz\n"
                "  Bitrate: %" PRIu32 " b/s\n"
                "  Deviation: %" PRIu32 " Hz\n"
                "  CRC Enable: %s\n"
                "  Rx Start: %s",
                this->frequency_, this->bitrate_, this->deviation_, TRUEFALSE(this->crc_enable_),
                TRUEFALSE(this->rx_start_));
  if (this->can_send_) {
    ESP_LOGCONFIG(TAG, "  PA Power: %d dBm", this->pa_power_);
  }
  if (this->payload_length_ != 0) {
    ESP_LOGCONFIG(TAG, "  Payload Length: %u", this->payload_length_);
  }
}

}  // namespace esphome::cmt2300a
