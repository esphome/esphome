#include "template_climate.h"
#include "esphome/core/log.h"

namespace esphome::template_ {

ESPHOME_LOG_TAG(TAG, "template.climate");

void TemplateClimate::setup() {
  if (this->restore_mode_ == TemplateClimateRestoreMode::TEMPLATE_CLIMATE_RESTORE_MODE_RESTORE) {
    auto restore = this->restore_state_();
    if (restore.has_value()) {
      restore->apply(this);
    }
  }

  // Sensors publish every reading, not just changes, so only re-publish when the value moved.
  // NAN means the sensor went unavailable and is passed through rather than dropped; the second
  // check stops an unavailable sensor re-publishing forever, since NAN never equals NAN.
#ifdef USE_SENSOR
  if (this->temperature_sensor_ != nullptr) {
    this->current_temperature = this->temperature_sensor_->state;
    this->temperature_sensor_->add_on_state_callback([this](float state) {
      if (state != this->current_temperature && !(std::isnan(state) && std::isnan(this->current_temperature))) {
        this->current_temperature = state;
        this->publish_state();
      }
    });
  }

  if (this->humidity_sensor_ != nullptr) {
    this->current_humidity = this->humidity_sensor_->state;
    this->humidity_sensor_->add_on_state_callback([this](float state) {
      if (state != this->current_humidity && !(std::isnan(state) && std::isnan(this->current_humidity))) {
        this->current_humidity = state;
        this->publish_state();
      }
    });
  }
#endif
}

void TemplateClimate::dump_config() {
  LOG_CLIMATE("", "Template Climate", this);
  ESP_LOGCONFIG(TAG, "  Optimistic: %s", YESNO(this->optimistic_));
}

void TemplateClimate::control(const climate::ClimateCall &call) {
  // Each field present fires its set_*_action; on_control sees the whole call. optimistic: true
  // also applies the values right away, false waits for a climate.template.publish report.
  if (auto mode = call.get_mode()) {
    if (this->optimistic_)
      this->mode = *mode;
#ifdef USE_TEMPLATE_CLIMATE_SET_MODE_ACTION
    if (this->set_mode_action_ != nullptr)
      this->set_mode_action_(*mode);
#endif
  }

  if (auto target_temp = call.get_target_temperature()) {
    if (this->optimistic_)
      this->target_temperature = *target_temp;
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_ACTION
    if (this->set_target_temperature_action_ != nullptr)
      this->set_target_temperature_action_(*target_temp);
#endif
  }

  if (auto target_temp_low = call.get_target_temperature_low()) {
    if (this->optimistic_)
      this->target_temperature_low = *target_temp_low;
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_LOW_ACTION
    if (this->set_target_temperature_low_action_ != nullptr)
      this->set_target_temperature_low_action_(*target_temp_low);
#endif
  }

  if (auto target_temp_high = call.get_target_temperature_high()) {
    if (this->optimistic_)
      this->target_temperature_high = *target_temp_high;
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_HIGH_ACTION
    if (this->set_target_temperature_high_action_ != nullptr)
      this->set_target_temperature_high_action_(*target_temp_high);
#endif
  }

  if (auto target_humidity = call.get_target_humidity()) {
    if (this->optimistic_)
      this->target_humidity = *target_humidity;
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_HUMIDITY_ACTION
    if (this->set_target_humidity_action_ != nullptr)
      this->set_target_humidity_action_(*target_humidity);
#endif
  }

  if (auto fan_mode = call.get_fan_mode()) {
    if (this->optimistic_)
      this->set_fan_mode_(*fan_mode);
#ifdef USE_TEMPLATE_CLIMATE_SET_FAN_MODE_ACTION
    if (this->set_fan_mode_action_ != nullptr)
      this->set_fan_mode_action_(*fan_mode);
#endif
  }

  if (call.has_custom_fan_mode()) {
    if (this->optimistic_)
      this->set_custom_fan_mode_(call.get_custom_fan_mode());
#ifdef USE_TEMPLATE_CLIMATE_SET_CUSTOM_FAN_MODE_ACTION
    if (this->set_custom_fan_mode_action_ != nullptr)
      this->set_custom_fan_mode_action_(call.get_custom_fan_mode());
#endif
  }

  if (auto swing_mode = call.get_swing_mode()) {
    if (this->optimistic_)
      this->swing_mode = *swing_mode;
#ifdef USE_TEMPLATE_CLIMATE_SET_SWING_MODE_ACTION
    if (this->set_swing_mode_action_ != nullptr)
      this->set_swing_mode_action_(*swing_mode);
#endif
  }

  if (auto preset = call.get_preset()) {
    if (this->optimistic_)
      this->set_preset_(*preset);
#ifdef USE_TEMPLATE_CLIMATE_SET_PRESET_ACTION
    if (this->set_preset_action_ != nullptr)
      this->set_preset_action_(*preset);
#endif
  }

  if (call.has_custom_preset()) {
    if (this->optimistic_)
      this->set_custom_preset_(call.get_custom_preset());
#ifdef USE_TEMPLATE_CLIMATE_SET_CUSTOM_PRESET_ACTION
    if (this->set_custom_preset_action_ != nullptr)
      this->set_custom_preset_action_(call.get_custom_preset());
#endif
  }

  if (this->optimistic_)
    this->publish_state();
}

// A climate.template.publish report (and initial_state:) never goes through ClimateCall::validate_(),
// so check here instead -- otherwise a typo is published as state the receiving end will reject.
void TemplateClimate::set_mode(climate::ClimateMode mode) {
  if (!this->traits_.supports_mode(mode)) {
    ESP_LOGW(TAG, "'%s' - Unsupported mode %u", LOG_STR_ARG(this->get_log_name()), static_cast<unsigned>(mode));
    return;
  }
  this->mode = mode;
}

void TemplateClimate::set_swing_mode(climate::ClimateSwingMode swing_mode) {
  if (!this->traits_.supports_swing_mode(swing_mode)) {
    ESP_LOGW(TAG, "'%s' - Unsupported swing mode %u", LOG_STR_ARG(this->get_log_name()),
             static_cast<unsigned>(swing_mode));
    return;
  }
  this->swing_mode = swing_mode;
}

void TemplateClimate::set_fan_mode(climate::ClimateFanMode fan_mode) {
  if (!this->traits_.supports_fan_mode(fan_mode)) {
    ESP_LOGW(TAG, "'%s' - Unsupported fan mode %u", LOG_STR_ARG(this->get_log_name()), static_cast<unsigned>(fan_mode));
    return;
  }
  this->set_fan_mode_(fan_mode);
}

void TemplateClimate::set_preset(climate::ClimatePreset preset) {
  if (!this->traits_.supports_preset(preset)) {
    ESP_LOGW(TAG, "'%s' - Unsupported preset %u", LOG_STR_ARG(this->get_log_name()), static_cast<unsigned>(preset));
    return;
  }
  this->set_preset_(preset);
}

void TemplateClimate::set_custom_fan_mode(StringRef mode) {
  if (this->find_custom_fan_mode_(mode.c_str(), mode.size()) == nullptr) {
    ESP_LOGW(TAG, "'%s' - Unsupported custom fan mode '%s'", LOG_STR_ARG(this->get_log_name()), mode.c_str());
    return;
  }
  this->set_custom_fan_mode_(mode);
}

void TemplateClimate::set_custom_preset(StringRef preset) {
  if (this->find_custom_preset_(preset.c_str(), preset.size()) == nullptr) {
    ESP_LOGW(TAG, "'%s' - Unsupported custom preset '%s'", LOG_STR_ARG(this->get_log_name()), preset.c_str());
    return;
  }
  this->set_custom_preset_(preset);
}

}  // namespace esphome::template_
