#include "pca9635.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::pca9635 {

ESPHOME_LOG_TAG(TAG, "pca9635");

static constexpr uint8_t PCA9635_REGISTER_MODE1 = 0x00;
static constexpr uint8_t PCA9635_REGISTER_MODE2 = 0x01;
static constexpr uint8_t PCA9635_REGISTER_PWM0 = 0x02;
static constexpr uint8_t PCA9635_REGISTER_LEDOUT0 = 0x14;

// MODE1: normal mode (SLEEP = 0), all-call and subaddresses disabled.
static constexpr uint8_t PCA9635_MODE1_NORMAL = 0x00;
// MODE2: totem-pole outputs (OUTDRV = 1), outputs change on STOP, not inverted.
static constexpr uint8_t PCA9635_MODE2_TOTEM_POLE = 0x04;
// LEDOUT: LDRx = 10 for every channel -> individual PWM control through PWMx.
static constexpr uint8_t PCA9635_LEDOUT_PWM = 0xAA;
// Top bits of the register address enable auto-increment: 0x80 starts at PWM0 and wraps
// through all 16 PWM registers (PWM0..PWM15) in one transfer.
static constexpr uint8_t PCA9635_PWM_AUTOINC = 0x80 | PCA9635_REGISTER_PWM0;

void PCA9635Component::setup() {
  // Wake the oscillator and disable the LED All Call address.
  if (!this->setup_check(this->write_byte(PCA9635_REGISTER_MODE1, PCA9635_MODE1_NORMAL),
                         LOG_STR("PCA9635: MODE1 write failed")))
    return;
  // The oscillator needs up to 500 us before the PWM registers may be accessed.
  delayMicroseconds(500);

  if (!this->setup_check(this->write_byte(PCA9635_REGISTER_MODE2, PCA9635_MODE2_TOTEM_POLE),
                         LOG_STR("PCA9635: MODE2 write failed")))
    return;

  // Clear all PWM registers before enabling the outputs. The chip keeps its registers over an
  // MCU-only reset, so without this a channel could stay on while the cache believes it is 0.
  static constexpr uint8_t ZERO_PWM[16] = {};
  if (!this->setup_check(this->write_bytes(PCA9635_PWM_AUTOINC, ZERO_PWM, sizeof(ZERO_PWM)),
                         LOG_STR("PCA9635: PWM clear failed")))
    return;

  for (uint8_t reg = PCA9635_REGISTER_LEDOUT0; reg < PCA9635_REGISTER_LEDOUT0 + 4; reg++) {
    if (!this->setup_check(this->write_byte(reg, PCA9635_LEDOUT_PWM), LOG_STR("PCA9635: LEDOUT write failed")))
      return;
  }
}

void PCA9635Component::dump_config() {
  ESP_LOGCONFIG(TAG, "PCA9635:");
  LOG_I2C_DEVICE(this);
}

void PCA9635Component::loop() {
  if (!this->update_ || this->is_failed())
    return;

  for (uint8_t channel = 0; channel < 16; channel++) {
    if (this->pwm_values_[channel] == this->pwm_written_[channel])
      continue;
    // On failure the warning is set and the pending value is retried on the next loop.
    if (!this->status_comm_check(this->write_byte(PCA9635_REGISTER_PWM0 + channel, this->pwm_values_[channel])))
      return;
    this->pwm_written_[channel] = this->pwm_values_[channel];
  }

  this->status_clear_warning();
  this->update_ = false;
}

void PCA9635Component::write_channel(uint8_t channel, float state) {
  if (channel >= 16)
    return;
  state = clamp(state, 0.0f, 1.0f);
  const uint8_t value = static_cast<uint8_t>(lroundf(state * 255.0f));
  if (this->pwm_values_[channel] == value)
    return;
  this->pwm_values_[channel] = value;
  this->update_ = true;
}

}  // namespace esphome::pca9635
