#include "hlw8012.h"
#include "esphome/core/log.h"

namespace esphome::hlw8012 {

ESPHOME_LOG_TAG(TAG, "hlw8012");

void HLW8012Component::setup() {
  setup_output_pin(this->sel_pin_, this->current_mode_);
  this->cf_store_.pulse_counter_setup(this->cf_pin_);
  this->cf1_store_.pulse_counter_setup(this->cf1_pin_);
}
void HLW8012Component::dump_config() {
  ESP_LOGCONFIG(TAG,
                "HLW8012:\n"
                "  Change measurement mode every %" PRIu32 "\n"
                "  Multipliers: power %.6g, current %.6g, voltage %.6g",
                this->change_mode_every_, this->power_multiplier_, this->current_multiplier_,
                this->voltage_multiplier_);
  LOG_PIN("  SEL Pin: ", this->sel_pin_);
  LOG_PIN("  CF Pin: ", this->cf_pin_);
  LOG_PIN("  CF1 Pin: ", this->cf1_pin_);
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "Voltage", this->voltage_sensor_);
  LOG_SENSOR("  ", "Current", this->current_sensor_);
  LOG_SENSOR("  ", "Power", this->power_sensor_);
  LOG_SENSOR("  ", "Energy", this->energy_sensor_);
}
void HLW8012Component::update() {
  // HLW8012 has 50% duty cycle
  pulse_counter::pulse_counter_t raw_cf = this->cf_store_.read_raw_value();
  pulse_counter::pulse_counter_t raw_cf1 = this->cf1_store_.read_raw_value();
  float cf_hz = raw_cf / (this->get_update_interval() / 1000.0f);
  if (raw_cf <= 1) {
    // don't count single pulse as power
    cf_hz = 0.0f;
  }
  float cf1_hz = raw_cf1 / (this->get_update_interval() / 1000.0f);
  if (raw_cf1 <= 1) {
    // don't count single pulse as anything
    cf1_hz = 0.0f;
  }

  if (this->nth_value_++ < 2) {
    return;
  }

  float power = cf_hz * this->power_multiplier_;

  if (this->change_mode_at_ != 0 || this->change_mode_every_ == 0) {
    // Only read cf1 after one cycle. Apparently it's quite unstable after being changed.
    if (this->current_mode_) {
      float current = cf1_hz * this->current_multiplier_;
      ESP_LOGV(TAG, "Got power=%.1fW, current=%.1fA", power, current);
      PUBLISH_STATE(this->current_sensor_, current);
    } else {
      float voltage = cf1_hz * this->voltage_multiplier_;
      ESP_LOGV(TAG, "Got power=%.1fW, voltage=%.1fV", power, voltage);
      PUBLISH_STATE(this->voltage_sensor_, voltage);
    }
  }

  PUBLISH_STATE(this->power_sensor_, power);

  if (this->energy_sensor_ != nullptr) {
    cf_total_pulses_ += raw_cf;
    float energy = cf_total_pulses_ * this->power_multiplier_ / 3600;
    this->energy_sensor_->publish_state(energy);
  }

  if (this->change_mode_every_ != 0 && this->change_mode_at_++ == this->change_mode_every_) {
    this->current_mode_ = !this->current_mode_;
    ESP_LOGV(TAG, "Changing mode to %s mode",
             this->current_mode_ ? LOG_STR_LITERAL("CURRENT") : LOG_STR_LITERAL("VOLTAGE"));
    this->change_mode_at_ = 0;
    this->sel_pin_->digital_write(this->current_mode_);
  }
}

}  // namespace esphome::hlw8012
