#include "m5stack_8encoder.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include <algorithm>

namespace esphome::m5stack_8encoder {

ESPHOME_LOG_TAG(TAG, "m5stack_8encoder");
static constexpr uint8_t REG_ENCODER = 0x00;
static constexpr uint8_t REG_BUTTON = 0x50;
static constexpr uint8_t REG_SWITCH = 0x60;
static constexpr uint8_t REG_FIRMWARE = 0xFE;

#ifdef USE_SENSOR
void M5Stack8EncoderSensor::process_count(uint32_t count) {
  if (!this->has_baseline_) {
    this->previous_count_ = count;
    this->has_baseline_ = true;
    if (!this->initialized_ && this->publish_initial_value_)
      this->publish_state(this->value_);
    this->initialized_ = true;
    return;
  }
  // Unsigned subtraction also handles the device's 32-bit counter rollover.
  const uint32_t raw_delta = count - this->previous_count_;
  this->previous_count_ = count;
  const int64_t delta = raw_delta <= INT32_MAX ? int64_t(raw_delta) : int64_t(raw_delta) - (int64_t{1} << 32);
  const int32_t next = std::clamp<int64_t>(int64_t(this->value_) + delta, this->min_value_, this->max_value_);
  if (next != this->value_) {
    this->value_ = next;
    this->publish_state(next);
  }
}
#endif

bool M5Stack8Encoder::read_register_(uint8_t reg, uint8_t *data, size_t len) {
  return this->write(&reg, 1) == i2c::ERROR_OK && this->read(data, len) == i2c::ERROR_OK;
}

void M5Stack8Encoder::setup() { this->update(); }

void M5Stack8Encoder::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->last_update_ < this->update_interval_)
    return;
  this->last_update_ = now;
  this->update();
}

void M5Stack8Encoder::update() {
  bool success = true;
  if (!this->firmware_known_) {
    this->firmware_known_ = this->read_register_(REG_FIRMWARE, &this->firmware_version_, 1);
    success = this->firmware_known_;
  }
#ifdef USE_BINARY_SENSOR
  if (this->switch_ != nullptr) {
    uint8_t data;
    if (this->read_register_(REG_SWITCH, &data, 1)) {
      if (this->switch_initialized_)
        this->switch_->publish_state(data != 0);
      else
        this->switch_->publish_initial_state(data != 0);
      this->switch_initialized_ = true;
    } else {
      success = false;
    }
  }
#endif
#ifdef USE_SENSOR
  for (uint8_t channel = 0; channel < 8; channel++) {
    auto *encoder = this->encoders_[channel];
    if (encoder == nullptr)
      continue;
    uint8_t data[4];
    if (!this->read_register_(REG_ENCODER + 4 * channel, data, sizeof(data))) {
      encoder->reset_baseline();
      success = false;
      continue;
    }
    const uint32_t count = encode_value_le<uint32_t>(data);
    encoder->process_count(count);
  }
#endif
#ifdef USE_BINARY_SENSOR
  for (uint8_t channel = 0; channel < 8; channel++) {
    auto *button = this->buttons_[channel];
    if (button == nullptr)
      continue;
    uint8_t data;
    if (!this->read_register_(REG_BUTTON + channel, &data, 1)) {
      this->button_initialized_[channel] = false;
      success = false;
      continue;
    }
    if (channel == 4) {
      static uint16_t last_raw = 256;
      if (last_raw != data) {
        ESP_LOGD(TAG, "CH5 button register 0x54: raw=%u (0=pressed)", data);
        last_raw = data;
      }
    }
    if (this->button_initialized_[channel]) {
      button->publish_state(data == 0);
    } else {
      button->publish_initial_state(data == 0);
      this->button_initialized_[channel] = true;
    }
  }

#endif
  if (success)
    this->status_clear_warning();
  else
    this->status_set_warning();
}

void M5Stack8Encoder::dump_config() {
  ESP_LOGCONFIG(TAG, "M5Stack 8Encoder:");
  LOG_I2C_DEVICE(this);
  ESP_LOGCONFIG(TAG, "  Update interval: %u ms", (unsigned) this->update_interval_);
  if (this->firmware_known_)
    ESP_LOGCONFIG(TAG, "  Firmware version: %u", this->firmware_version_);
#ifdef USE_SENSOR
  for (auto *encoder : this->encoders_)
    LOG_SENSOR("  ", "Encoder", encoder);
#endif
#ifdef USE_BINARY_SENSOR
  for (auto *button : this->buttons_)
    LOG_BINARY_SENSOR("  ", "Button", button);
  LOG_BINARY_SENSOR("  ", "Switch", this->switch_);
#endif
}

}  // namespace esphome::m5stack_8encoder
