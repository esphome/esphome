#include "tlc59208f_output.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::tlc59208f {

ESPHOME_LOG_TAG(TAG, "tlc59208f");

// Software reset call data bytes
static constexpr uint8_t SWRST_SEQ[2] = {0xa5, 0x5a};

static constexpr uint8_t REG_MODE1 = 0x00;
static constexpr uint8_t REG_MODE2 = 0x01;
static constexpr uint8_t REG_PWM0 = 0x02;
// GRPPWM and GRPFREQ follow the PWM registers, then the LEDOUT registers
static constexpr uint8_t GROUP_REGISTERS = 2;
// Top bit of the register address: increment through the registers
static constexpr uint8_t AUTO_INCREMENT = 0x80;
// LDRx = 10 for the four channels of a LEDOUT register: individual PWM
static constexpr uint8_t LEDOUT_PWM = 0xAA;
// LDRx = 01: fully on. PWM 0xFF is only 255/256 on, a short pulse every period
static constexpr uint8_t LDR_ON = 0x01;
static constexpr uint8_t LDR_PWM = 0x02;
static constexpr uint8_t CHANNELS_PER_LEDOUT = 4;
static constexpr uint8_t FULL_ON = 0xFF;

void TLC59208FOutput::setup() {
  // The reset call reaches every device of this kind on the bus, none of which acknowledges the data
  if (this->reset_address_ != 0 &&
      this->bus_->write_readv(this->reset_address_, SWRST_SEQ, sizeof(SWRST_SEQ), nullptr, 0) != i2c::ERROR_OK) {
    this->mark_failed(LOG_STR("RESET failed"));
    return;
  }
  // Clearing SLEEP starts the oscillator, which needs up to 500 us before the PWM registers may be accessed
  if (!this->setup_check(this->write_byte(REG_MODE1, this->mode1_)))
    return;
  delayMicroseconds(500);

  // The chip keeps its registers over an MCU-only reset, so clear the PWM values before enabling the outputs
  uint8_t ledout[MAX_CHANNELS / CHANNELS_PER_LEDOUT];
  memset(ledout, LEDOUT_PWM, sizeof(ledout));
  this->setup_check(this->write_byte(REG_MODE2, this->mode2_) &&
                    this->write_bytes(AUTO_INCREMENT | REG_PWM0, this->pwm_written_, this->channels_) &&
                    this->write_bytes(AUTO_INCREMENT | (REG_PWM0 + this->channels_ + GROUP_REGISTERS), ledout,
                                      this->channels_ / CHANNELS_PER_LEDOUT));
}

void TLC59208FOutput::dump_config() {
  ESP_LOGCONFIG(TAG,
                "TLC59208F:\n"
                "  Channels: %u\n"
                "  Mode: 0x%02X",
                this->channels_, this->mode2_);
  LOG_I2C_DEVICE(this);
}

void TLC59208FOutput::loop() {
  for (uint8_t channel = 0; channel < this->channels_; channel++) {
    const uint8_t value = this->pwm_values_[channel];
    const uint8_t old = this->pwm_written_[channel];
    if (value == old)
      continue;
    // On failure the warning is set and the pending value is written again on the next loop
    bool ok = value == FULL_ON || this->write_byte(REG_PWM0 + channel, value);
    if (ok && (value == FULL_ON) != (old == FULL_ON))
      ok = this->write_ledout_(channel, value);
    if (!this->status_comm_check(ok))
      return;
    this->pwm_written_[channel] = value;
  }

  this->status_clear_warning();
  this->disable_loop();
}

bool TLC59208FOutput::write_ledout_(uint8_t channel, uint8_t value) {
  const uint8_t first = channel - channel % CHANNELS_PER_LEDOUT;
  uint8_t ledout = 0;
  for (uint8_t i = 0; i < CHANNELS_PER_LEDOUT; i++) {
    const uint8_t v = first + i == channel ? value : this->pwm_written_[first + i];
    ledout |= (v == FULL_ON ? LDR_ON : LDR_PWM) << (2 * i);
  }
  return this->write_byte(REG_PWM0 + this->channels_ + GROUP_REGISTERS + first / CHANNELS_PER_LEDOUT, ledout);
}

void TLC59208FOutput::write_channel(uint8_t channel, float state) {
  const auto value = static_cast<uint8_t>(lroundf(state * 255.0f));
  if (this->pwm_values_[channel] == value)
    return;
  this->pwm_values_[channel] = value;
  this->enable_loop();
}

}  // namespace esphome::tlc59208f
