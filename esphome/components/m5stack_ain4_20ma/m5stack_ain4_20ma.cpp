#include "m5stack_ain4_20ma.h"

namespace esphome::m5stack_ain4_20ma {

ESPHOME_LOG_TAG(TAG, "m5stack_ain4_20ma");

void M5StackAIN420MAComponent::setup() {
  if (!this->log_firmware_version_()) {
    ESP_LOGW(TAG,
             "No response at 0x%02X. Check the Grove cable, the 5V supply of the unit and that the unit is "
             "wired for the type of sensor in use.",
             static_cast<unsigned>(this->address_));
  }
}

bool M5StackAIN420MAComponent::log_firmware_version_() {
  uint8_t version = 0;
  if (!this->read_byte(M5STACK_AIN4_20MA_REG_FIRMWARE_VERSION, &version))
    return false;

  this->firmware_version_logged_ = true;
  ESP_LOGI(TAG, "Firmware version: %u", static_cast<unsigned>(version));
  return true;
}

bool M5StackAIN420MAComponent::read_u16_le_(uint8_t reg, uint16_t *value) {
  uint8_t data[2];
  if (this->read_register(reg, data, 2) != i2c::ERROR_OK)
    return false;
  *value = static_cast<uint16_t>(data[0] | (data[1] << 8));
  return true;
}

bool M5StackAIN420MAComponent::write_u16_le_(uint8_t reg, uint16_t value) {
  const uint8_t data[2] = {static_cast<uint8_t>(value & 0xFF), static_cast<uint8_t>(value >> 8)};
  return this->write_register(reg, data, 2) == i2c::ERROR_OK;
}

void M5StackAIN420MAComponent::update() {
  // A unit plugged in after boot still gets its version logged on the first
  // successful poll.
  if (!this->firmware_version_logged_)
    this->log_firmware_version_();

  if (this->calibration_pending_) {
    if (millis() - this->calibration_time_ < M5STACK_AIN4_20MA_CALIBRATION_SETTLE_MS)
      return;
    this->calibration_pending_ = false;
  }

  bool read_any = false;
  bool read_failed = false;

  for (uint8_t channel = 0; channel < M5STACK_AIN4_20MA_CHANNEL_COUNT; channel++) {
    if (this->current_sensors_[channel] != nullptr) {
      uint16_t raw = 0;
      if (this->read_u16_le_(M5STACK_AIN4_20MA_REG_CURRENT + 2 * channel, &raw)) {
        const float current_ma = raw / 100.0f;
        this->current_sensors_[channel]->publish_state(current_ma);
        read_any = true;

        if (current_ma > 30.0f || current_ma < 3.6f) {
          if (!this->out_of_range_warned_[channel]) {
            this->out_of_range_warned_[channel] = true;
            if (current_ma < 3.6f) {
              ESP_LOGW(TAG,
                       "Channel %u reads %.2f mA, below the 4-20 mA range. The input may be open or the transmitter "
                       "may have failed.",
                       static_cast<unsigned>(channel), current_ma);
            } else {
              ESP_LOGW(TAG,
                       "Channel %u reads %.2f mA, above the 4-20 mA range. The unit may be uncalibrated or the "
                       "input may be over-driven; run the m5stack_ain4_20ma.calibrate action with a known reference "
                       "current.",
                       static_cast<unsigned>(channel), current_ma);
            }
          }
        } else {
          this->out_of_range_warned_[channel] = false;
        }
      } else {
        if (!this->read_error_warned_) {
          this->read_error_warned_ = true;
          ESP_LOGW(TAG, "Failed to read the current register of channel %u", static_cast<unsigned>(channel));
        }
        this->current_sensors_[channel]->publish_state(NAN);
        read_failed = true;
      }
    }

    if (this->adc_sensors_[channel] != nullptr) {
      uint16_t raw = 0;
      if (this->read_u16_le_(M5STACK_AIN4_20MA_REG_ADC + 2 * channel, &raw)) {
        this->adc_sensors_[channel]->publish_state(static_cast<float>(raw));
        read_any = true;
      } else {
        if (!this->read_error_warned_) {
          this->read_error_warned_ = true;
          ESP_LOGW(TAG, "Failed to read the ADC register of channel %u", static_cast<unsigned>(channel));
        }
        this->adc_sensors_[channel]->publish_state(NAN);
        read_failed = true;
      }
    }
  }

  if (read_failed) {
    this->status_set_warning();
  } else if (read_any) {
    this->status_clear_warning();
    this->read_error_warned_ = false;
  }
}

void M5StackAIN420MAComponent::calibrate(uint8_t channel, float reference_current_ma) {
  if (channel >= M5STACK_AIN4_20MA_CHANNEL_COUNT) {
    ESP_LOGE(TAG, "Invalid channel %u", static_cast<unsigned>(channel));
    return;
  }
  if (!(reference_current_ma > 0.0f)) {
    ESP_LOGW(TAG, "Ignoring calibration with a non-positive reference current (%.3f mA)", reference_current_ma);
    return;
  }
  if (reference_current_ma > 655.35f) {
    ESP_LOGW(TAG, "Ignoring calibration reference %.2f mA: the register is limited to 655.35 mA", reference_current_ma);
    return;
  }

  // The protocol stores the reference in units of 0.01 mA (1e-5 A), little endian.
  uint16_t value = static_cast<uint16_t>(lroundf(reference_current_ma * 100.0f));
  if (value == 0)
    value = 1;

  if (!this->write_u16_le_(M5STACK_AIN4_20MA_REG_CALIBRATION + 2 * channel, value)) {
    ESP_LOGE(TAG, "Failed to write the calibration reference of channel %u", static_cast<unsigned>(channel));
    this->status_set_warning();
    return;
  }

  this->out_of_range_warned_[channel] = false;
  this->calibration_time_ = millis();
  this->calibration_pending_ = true;
  ESP_LOGI(TAG,
           "Channel %u: reference current %.2f mA written (0x%04X). The unit recalculates its V/A factor and "
           "keeps it in flash; measurement reads resume after %u ms.",
           static_cast<unsigned>(channel), reference_current_ma, value,
           static_cast<unsigned>(M5STACK_AIN4_20MA_CALIBRATION_SETTLE_MS));
}

void M5StackAIN420MAComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "M5Stack AIN4-20mA:");
  LOG_I2C_DEVICE(this);
  if (this->is_failed())
    return;
  LOG_UPDATE_INTERVAL(this);
  for (uint8_t channel = 0; channel < M5STACK_AIN4_20MA_CHANNEL_COUNT; channel++) {
    if (this->current_sensors_[channel] == nullptr && this->adc_sensors_[channel] == nullptr)
      continue;
    ESP_LOGCONFIG(TAG, "  Channel %u:", static_cast<unsigned>(channel));
    LOG_SENSOR("    ", "Current", this->current_sensors_[channel]);
    LOG_SENSOR("    ", "ADC", this->adc_sensors_[channel]);
  }
}

}  // namespace esphome::m5stack_ain4_20ma
