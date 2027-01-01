#include "drv2605.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <utility>

namespace esphome::drv2605 {

ESPHOME_LOG_TAG(TAG, "drv2605");

// Auto calibration takes up to 1.2 s
static constexpr uint32_t CALIBRATION_TIMEOUT_MS = 2000;
// The chip accepts I2C 250 us after EN rises
static constexpr uint32_t ENABLE_DELAY_US = 1000;

void DRV2605Component::setup() {
  if (this->enable_pin_ != nullptr) {
    this->enable_pin_->setup();
    this->enable_pin_->digital_write(true);
    delayMicroseconds(ENABLE_DELAY_US);
  }
  uint8_t status = 0;
  if (!this->setup_check(this->read_byte(DRV2605_REG_STATUS, &status), LOG_STR("Not found"))) {
    return;
  }
  this->device_id_ = status >> 5;
  if (!this->setup_check(this->device_id_ == DRV2605_ID || this->device_id_ == DRV2605L_ID,
                         LOG_STR("Unknown device id")) ||
      !this->setup_check(this->configure_(), LOG_STR("Configuration failed"))) {
    return;
  }
  if (this->auto_calibrate_ && this->write_byte(DRV2605_REG_MODE, DRV2605_MODE_AUTO_CALIBRATION) &&
      this->write_byte(DRV2605_REG_GO, DRV2605_GO)) {
    this->state_ = State::CALIBRATING;
    this->started_ms_ = millis();
    this->poll_.mark(this->started_ms_);
    return;
  }
  if (this->auto_calibrate_) {
    this->status_set_warning(LOG_STR("Auto calibration failed"));
  }
  this->finish_(true);
}

bool DRV2605Component::configure_() {
  if (!this->write_byte(DRV2605_REG_MODE, DRV2605_MODE_INTERNAL_TRIGGER) ||
      !this->update_register(DRV2605_REG_FEEDBACK, DRV2605_FEEDBACK_LRA, this->lra_ ? DRV2605_FEEDBACK_LRA : 0) ||
      !this->write_byte(DRV2605_REG_LIBRARY, this->library_)) {
    return false;
  }
  if (this->rated_voltage_ != 0 && !this->write_byte(DRV2605_REG_RATED_VOLTAGE, this->rated_voltage_)) {
    return false;
  }
  if (this->overdrive_clamp_ != 0 && !this->write_byte(DRV2605_REG_OD_CLAMP, this->overdrive_clamp_)) {
    return false;
  }
  return this->drive_time_ == 0 ||
         this->update_register(DRV2605_REG_CONTROL1, DRV2605_CONTROL1_DRIVE_TIME, this->drive_time_);
}

void DRV2605Component::loop() {
  if (this->state_ == State::IDLE) {
    this->disable_loop();
    return;
  }
  const uint32_t now = App.get_loop_component_start_time();
  if (!this->poll_.allow(now)) {
    return;
  }
  uint8_t go = 0;
  if (!this->read_byte(DRV2605_REG_GO, &go)) {
    this->finish_(false);
    return;
  }
  if (go & DRV2605_GO) {
    if (this->state_ == State::CALIBRATING && now - this->started_ms_ >= CALIBRATION_TIMEOUT_MS) {
      this->status_set_warning(LOG_STR("Auto calibration timed out"));
      this->finish_(this->write_byte(DRV2605_REG_GO, 0));
    }
    return;
  }
  if (this->state_ == State::CALIBRATING) {
    this->finish_calibration_();
  }
  this->finish_(true);
}

void DRV2605Component::finish_calibration_() {
  uint8_t status = 0;
  uint8_t feedback = 0;
  if (!this->read_byte(DRV2605_REG_STATUS, &status) || (status & DRV2605_STATUS_DIAG_RESULT) != 0 ||
      !this->read_byte(DRV2605_REG_CAL_COMPENSATION, &this->compensation_) ||
      !this->read_byte(DRV2605_REG_CAL_BACK_EMF, &this->back_emf_) ||
      !this->read_byte(DRV2605_REG_FEEDBACK, &feedback)) {
    this->status_set_warning(LOG_STR("Auto calibration failed"));
    return;
  }
  this->back_emf_gain_ = feedback & DRV2605_FEEDBACK_BACK_EMF_GAIN;
  this->calibrated_ = true;
  ESP_LOGD(TAG, "Calibrated: compensation 0x%02X, back-EMF 0x%02X, back-EMF gain %u", this->compensation_,
           this->back_emf_, this->back_emf_gain_);
}

// Ends calibration or playback in internal trigger mode, in standby
void DRV2605Component::finish_(bool ok) {
  this->state_ = State::IDLE;
  // Standby is written even after a failure, so the chip stops if it can
  if (!this->write_byte(DRV2605_REG_MODE, DRV2605_MODE_INTERNAL_TRIGGER | DRV2605_MODE_STANDBY) || !ok) {
    ESP_LOGW(TAG, "Communication failed");
  }
  this->disable_loop();
  if (this->pending_length_ != 0) {
    this->play_sequence(this->pending_.data(), std::exchange(this->pending_length_, 0));
  }
}

void DRV2605Component::play_effect(uint8_t effect) {
  if (effect == 0 || effect > DRV2605_MAX_EFFECT) {
    ESP_LOGW(TAG, "Effect %u is not in the library", effect);
    return;
  }
  this->play_sequence(&effect, 1);
}

void DRV2605Component::play_sequence(const uint8_t *data, size_t len) {
  if (this->is_failed() || len == 0) {
    return;
  }
  if (len > DRV2605_SEQUENCE_LENGTH) {
    ESP_LOGW(TAG, "Sequence of %u entries cut to %u", (unsigned) len, DRV2605_SEQUENCE_LENGTH);
    len = DRV2605_SEQUENCE_LENGTH;
  }
  for (size_t i = 0; i < len; i++) {
    if ((data[i] & DRV2605_SEQUENCE_WAIT) == 0 && (data[i] == 0 || data[i] > DRV2605_MAX_EFFECT)) {
      ESP_LOGW(TAG, "Effect %u is not in the library", data[i]);
      return;
    }
  }
  // A shorter sequence ends at a zero entry
  std::array<uint8_t, DRV2605_SEQUENCE_LENGTH> sequence{};
  std::copy_n(data, len, sequence.begin());
  if (this->state_ == State::CALIBRATING) {
    this->pending_ = sequence;
    this->pending_length_ = len;
    return;
  }
  if ((this->state_ == State::PLAYING && !this->write_byte(DRV2605_REG_GO, 0)) ||
      !this->write_byte(DRV2605_REG_MODE, DRV2605_MODE_INTERNAL_TRIGGER) ||
      !this->write_bytes(DRV2605_REG_SEQUENCE, sequence) || !this->write_byte(DRV2605_REG_GO, DRV2605_GO)) {
    this->finish_(false);
    return;
  }
  this->state_ = State::PLAYING;
  this->poll_.mark(App.get_loop_component_start_time());
  this->enable_loop();
}

void DRV2605Component::stop() {
  this->pending_length_ = 0;
  if (this->state_ != State::PLAYING) {
    return;
  }
  this->finish_(this->write_byte(DRV2605_REG_GO, 0));
}

void DRV2605Component::dump_config() {
  ESP_LOGCONFIG(TAG,
                "DRV2605:\n"
                "  Device ID: %u\n"
                "  Actuator: %s\n"
                "  Library: %u",
                this->device_id_, this->lra_ ? LOG_STR_LITERAL("LRA") : LOG_STR_LITERAL("ERM"), this->library_);
  LOG_PIN("  Enable Pin: ", this->enable_pin_);
  LOG_I2C_DEVICE(this);
  if (this->calibrated_) {
    ESP_LOGCONFIG(TAG,
                  "  Calibration:\n"
                  "    Compensation: 0x%02X\n"
                  "    Back-EMF: 0x%02X\n"
                  "    Back-EMF Gain: %u",
                  this->compensation_, this->back_emf_, this->back_emf_gain_);
  }
}

}  // namespace esphome::drv2605
