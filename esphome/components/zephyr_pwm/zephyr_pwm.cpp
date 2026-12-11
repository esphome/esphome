#ifdef USE_ZEPHYR

#include "zephyr_pwm.h"

#include <cmath>

#include <zephyr/drivers/pwm.h>

namespace esphome::zephyr_pwm {

ESPHOME_LOG_TAG(TAG, "zephyr_pwm");

// The range of validate_frequency in output.py
static constexpr float MIN_FREQUENCY = 3.815f;
static constexpr float MAX_FREQUENCY = 1e7f;

void ZephyrPWMChannel::setup() {
  if (!device_is_ready(this->device_)) {
    ESP_LOGE(TAG, "PWM is not ready.");
    this->mark_failed();
    return;
  }
}

void ZephyrPWMChannel::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Zephyr PWM:\n"
                "  Channel: %u\n"
                "  Period: %u ns",
                this->channel_, this->period_ns_);
  LOG_FLOAT_OUTPUT(this);
}
void ZephyrPWMChannel::update_frequency(float frequency) {
  if (std::isnan(frequency) || frequency < MIN_FREQUENCY || frequency > MAX_FREQUENCY) {
    ESP_LOGE(TAG, "Invalid frequency %.1f Hz", frequency);
    return;
  }
  this->period_ns_ = static_cast<uint32_t>(1e9f / frequency);
  this->write_state(this->state_);
}

void HOT ZephyrPWMChannel::write_state(float state) {
  this->state_ = state;
  uint32_t pulse_width_ns = state * this->period_ns_;
  pwm_flags_t flags = this->pin_inverted_ ? PWM_POLARITY_INVERTED : PWM_POLARITY_NORMAL;
  int err = pwm_set(this->device_, this->channel_, this->period_ns_, pulse_width_ns, flags);
  if (err != 0) {
    ESP_LOGE(TAG, "Failed to set PWM output: channel=%u, period=%u ns, pulse_width=%u ns, error=%d", this->channel_,
             this->period_ns_, pulse_width_ns, err);
  }
}

}  // namespace esphome::zephyr_pwm

#endif  // USE_ZEPHYR
