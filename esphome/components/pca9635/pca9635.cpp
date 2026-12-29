#include "pca9635.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::pca9635 {

ESPHOME_LOG_TAG(TAG, "pca9635");

static constexpr uint8_t PCA9635_REGISTER_MODE1 = 0x00;
static constexpr uint8_t PCA9635_REGISTER_MODE2 = 0x01;
static constexpr uint8_t PCA9635_REGISTER_PWM0 = 0x02;
static constexpr uint8_t PCA9635_REGISTER_LEDOUT0 = 0x14;

// MODE1: normal mode (SLEEP = 0), all-call and subaddresses disabled, no auto-increment for single writes.
static constexpr uint8_t PCA9635_MODE1_NORMAL = 0x00;
// MODE2: totem-pole outputs (OUTDRV = 1), outputs change on STOP, not inverted.
static constexpr uint8_t PCA9635_MODE2_TOTEM_POLE = 0x04;
// LEDOUT: LDRx = 10 for every channel -> individual PWM control through PWMx.
static constexpr uint8_t PCA9635_LEDOUT_PWM = 0xAA;

void PCA9635Component::setup() {
  // Wake the oscillator and disable the LED All Call address.
  if (!this->write_byte(PCA9635_REGISTER_MODE1, PCA9635_MODE1_NORMAL)) {
    this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
    return;
  }
  // The oscillator needs up to 500 us before the PWM registers may be accessed.
  delayMicroseconds(500);

  if (!this->write_byte(PCA9635_REGISTER_MODE2, PCA9635_MODE2_TOTEM_POLE)) {
    this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
    return;
  }

  for (uint8_t reg = PCA9635_REGISTER_LEDOUT0; reg < PCA9635_REGISTER_LEDOUT0 + 4; reg++) {
    if (!this->write_byte(reg, PCA9635_LEDOUT_PWM)) {
      this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
      return;
    }
  }
}

void PCA9635Component::dump_config() {
  ESP_LOGCONFIG(TAG,
                "PCA9635:\n"
                "  Address: 0x%02X",
                this->address_);
  for (uint8_t channel = 0; channel < 16; channel++) {
    if (this->channel_used_[channel]) {
      ESP_LOGCONFIG(TAG, "  Channel %u: %.1f%%", channel, this->pwm_values_[channel] * 100.0f / 255.0f);
    }
  }
}

void PCA9635Component::register_channel(uint8_t channel) {
  if (channel < 16)
    this->channel_used_[channel] = true;
}

void PCA9635Component::write_channel(uint8_t channel, float state) {
  if (channel >= 16)
    return;
  state = clamp(state, 0.0f, 1.0f);
  const uint8_t value = static_cast<uint8_t>(lroundf(state * 255.0f));
  if (this->pwm_values_[channel] == value)
    return;
  if (!this->status_comm_check(this->write_byte(PCA9635_REGISTER_PWM0 + channel, value)))
    return;
  this->pwm_values_[channel] = value;
}

}  // namespace esphome::pca9635
