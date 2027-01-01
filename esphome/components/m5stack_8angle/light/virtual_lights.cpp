#include "virtual_lights.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

#ifdef USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS

namespace esphome::m5stack_8angle {

ESPHOME_LOG_TAG(TAG, "m5stack_8angle");

light::LightTraits AngleLight::get_traits() {
  light::LightTraits traits;
  traits.set_supported_color_modes({light::ColorMode::BRIGHTNESS});
  return traits;
}

void AngleLight::write_state(light::LightState *state) {
  // A remote turn-on must not override the physical master switch.
  if (!this->parent_->enabled())
    this->enforce_off();
}

void AngleLight::enforce_off() {
  if (this->state_ == nullptr)
    return;
  // A turn-off transition has remote values off while current values are still on.
  if (!this->state_->remote_values.is_on() && !this->state_->current_values.is_on() &&
      !this->state_->is_transitioning())
    return;
  auto call = this->state_->turn_off();
  call.set_transition_length(0);
  call.set_publish(true);
  call.set_save(false);
  call.perform();
}

void AngleLight::publish_level(uint8_t percent) {
  if (this->state_ == nullptr)
    return;
  auto call = this->state_->make_call();
  call.set_state(percent > 0);
  call.set_brightness(percent / 100.0f);
  call.set_transition_length(0);
  call.set_publish(true);
  call.set_save(false);
  call.perform();
}

void VirtualLights::disable_() {
  this->enabled_ = false;
  this->initialized_ = false;
  for (auto *channel : this->channels_) {
    if (channel != nullptr)
      channel->enforce_off();
  }
}

void VirtualLights::setup() { this->last_step_ = millis(); }

void VirtualLights::fail_(uint8_t reg, const char *stage, int error) {
  if (!this->status_has_warning()) {
    ESP_LOGW(TAG, "Register 0x%02X %s failed (%d); retry in 1s", reg, stage, error);
  }
  this->status_set_warning(LOG_STR("Invalid or unavailable I2C sample"));
  this->disable_();
  this->sample_ = 0;
  this->wait_ms_ = 1000;
}

void VirtualLights::finish_cycle_() {
  const uint32_t elapsed = App.get_loop_component_start_time() - this->cycle_start_ms_;
  this->sample_ = 0;
  this->wait_ms_ = this->update_interval_ > elapsed ? this->update_interval_ - elapsed : 0;
  if (this->status_has_warning()) {
    ESP_LOGI(TAG, "Unit 8Angle input recovered");
    this->status_clear_warning();
  }
}

void VirtualLights::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->last_step_ < this->wait_ms_)
    return;
  this->last_step_ = now;
  if (this->sample_ == 0)
    this->cycle_start_ms_ = now;

  // Check SW before and after the eight-channel sample so an off switch wins
  // over readings collected earlier in this cycle.
  const bool is_switch = this->sample_ == 0 || this->sample_ == 9;
  const uint8_t reg = is_switch ? M5STACK_8ANGLE_REGISTER_DIGITAL_INPUT
                                : M5STACK_8ANGLE_REGISTER_ANALOG_INPUT_12B + (this->sample_ - 1) * 2;
  // The Unit requires STOP between register selection and the read transaction.
  auto err = this->parent_->write(&reg, 1);
  if (err != i2c::ERROR_OK) {
    this->fail_(reg, "select", int(err));
    return;
  }
  uint8_t data[2]{};
  err = this->parent_->read(data, is_switch ? 1 : 2);
  if (err != i2c::ERROR_OK) {
    this->fail_(reg, "read", int(err));
    return;
  }
  this->wait_ms_ = 0;

  if (is_switch) {
    if (data[0] > 1) {
      this->fail_(reg, "validate", data[0]);
      return;
    }
    if (data[0] == 0) {
      this->disable_();
      this->finish_cycle_();
      return;
    }
    if (this->sample_ == 9) {
      this->enabled_ = true;
      for (size_t i = 0; i < this->channels_.size(); i++) {
        if (this->channels_[i] != nullptr && (!this->initialized_ || this->pending_levels_[i] != this->levels_[i]))
          this->channels_[i]->publish_level(this->pending_levels_[i]);
      }
      this->levels_ = this->pending_levels_;
      this->initialized_ = true;
      this->finish_cycle_();
      return;
    }
  } else {
    const uint16_t raw = encode_uint16(data[1], data[0]);
    if (raw > 4095) {
      this->fail_(reg, "validate", raw);
      return;
    }
    // The Unit ADC value decreases as the knob turns clockwise.
    this->pending_levels_[this->sample_ - 1] = 100 - (uint32_t(raw) * 100 + 2047) / 4095;
  }
  this->sample_++;
  // Leave the next register selection to the next main-loop iteration.
}

void VirtualLights::dump_config() {
  ESP_LOGCONFIG(TAG, "M5Stack Unit 8Angle virtual lights:\n  Update interval: %" PRIu32 " ms", this->update_interval_);
}

}  // namespace esphome::m5stack_8angle

#endif
