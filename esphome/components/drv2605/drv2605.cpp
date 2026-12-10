#include "drv2605.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <array>

namespace esphome::drv2605 {

ESPHOME_LOG_TAG(TAG, "drv2605");

static constexpr uint32_t POLL_INTERVAL_MS = 20;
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
  if (!this->read_byte(DRV2605_REG_STATUS, &status)) {
    this->mark_failed(LOG_STR("Not found"));
    return;
  }
  this->device_id_ = status >> 5;
  if (this->device_id_ != DRV2605_ID && this->device_id_ != DRV2605L_ID) {
    this->mark_failed(LOG_STR("Unknown device id"));
    return;
  }
  if (!this->configure_()) {
    this->mark_failed(LOG_STR("Configuration failed"));
    return;
  }
  if (this->auto_calibrate_ && this->write_byte(DRV2605_REG_MODE, DRV2605_MODE_AUTO_CALIBRATION) &&
      this->write_byte(DRV2605_REG_GO, DRV2605_GO)) {
    this->state_ = State::CALIBRATING;
    this->started_ms_ = this->polled_ms_ = millis();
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
  if (this->has_rated_voltage_ && !this->write_byte(DRV2605_REG_RATED_VOLTAGE, this->rated_voltage_)) {
    return false;
  }
  if (this->has_overdrive_clamp_ && !this->write_byte(DRV2605_REG_OD_CLAMP, this->overdrive_clamp_)) {
    return false;
  }
  return !this->has_drive_time_ ||
         this->update_register(DRV2605_REG_CONTROL1, DRV2605_CONTROL1_DRIVE_TIME, this->drive_time_);
}

void DRV2605Component::loop() {
  if (this->state_ == State::IDLE) {
    this->disable_loop();
    return;
  }
  const uint32_t now = millis();
  if (now - this->polled_ms_ < POLL_INTERVAL_MS) {
    return;
  }
  this->polled_ms_ = now;
  uint8_t go = 0;
  if (!this->read_byte(DRV2605_REG_GO, &go)) {
    this->finish_(false);
    return;
  }
  if (go & DRV2605_GO) {
    if (this->state_ == State::CALIBRATING && now - this->started_ms_ >= CALIBRATION_TIMEOUT_MS) {
      this->write_byte(DRV2605_REG_GO, 0);
      this->status_set_warning(LOG_STR("Auto calibration timed out"));
      this->finish_(true);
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
  if (this->state_ == State::CALIBRATING) {
    ESP_LOGW(TAG, "Calibrating, playback ignored");
    return;
  }
  // A shorter sequence ends at a zero entry
  std::array<uint8_t, DRV2605_SEQUENCE_LENGTH> sequence{};
  std::copy_n(data, std::min<size_t>(len, sequence.size()), sequence.begin());
  if ((this->state_ == State::PLAYING && !this->write_byte(DRV2605_REG_GO, 0)) ||
      !this->write_byte(DRV2605_REG_MODE, DRV2605_MODE_INTERNAL_TRIGGER) ||
      !this->write_bytes(DRV2605_REG_SEQUENCE, sequence) || !this->write_byte(DRV2605_REG_GO, DRV2605_GO)) {
    this->finish_(false);
    return;
  }
  this->state_ = State::PLAYING;
  this->polled_ms_ = millis();
  this->enable_loop();
}

void DRV2605Component::stop() {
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
  if (this->is_failed()) {
    ESP_LOGE(TAG, ESP_LOG_MSG_COMM_FAIL);
  }
}

}  // namespace esphome::drv2605
