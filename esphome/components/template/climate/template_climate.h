#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/climate/climate.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

namespace esphome::template_ {

enum class TemplateClimateRestoreMode {
  TEMPLATE_CLIMATE_RESTORE_MODE_NO_RESTORE,
  TEMPLATE_CLIMATE_RESTORE_MODE_RESTORE,
};

class TemplateClimate final : public climate::Climate, public Component {
#ifdef USE_SENSOR
  // Codegen adds the matching feature flags, so the configuration alone decides them.
  SUB_SENSOR(temperature)
  SUB_SENSOR(humidity)
#endif

 public:
  void setup() override;
  void dump_config() override;

  climate::ClimateTraits traits() override { return this->traits_; }

  void add_feature_flags(uint32_t flags) { this->traits_.add_feature_flags(flags); }
  void set_temperature_unit(TemperatureUnit unit) {
    this->traits_.set_temperature_unit(unit);
    // Visual overrides still apply on top of the converted default range
    this->traits_.set_visual_min_temperature(celsius_to(climate::ClimateTraits::DEFAULT_VISUAL_MIN_TEMPERATURE, unit));
    this->traits_.set_visual_max_temperature(celsius_to(climate::ClimateTraits::DEFAULT_VISUAL_MAX_TEMPERATURE, unit));
  }

  void add_supported_mode(climate::ClimateMode mode) { this->traits_.add_supported_mode(mode); }
  void add_supported_fan_mode(climate::ClimateFanMode mode) { this->traits_.add_supported_fan_mode(mode); }
  void add_supported_swing_mode(climate::ClimateSwingMode mode) { this->traits_.add_supported_swing_mode(mode); }
  void add_supported_preset(climate::ClimatePreset preset) { this->traits_.add_supported_preset(preset); }

  void set_optimistic(bool optimistic) { this->optimistic_ = optimistic; }
  void set_restore_mode(TemplateClimateRestoreMode restore_mode) { this->restore_mode_ = restore_mode; }

  // Fired from control() for each field the call carries, so a device-backed config can forward
  // it on. Which of these are configured also decides the two-point/target-humidity traits.
  void set_set_mode_action(void (*callback)(const climate::ClimateMode &)) { this->set_mode_action_ = callback; }
  void set_set_target_temperature_action(void (*callback)(const float &)) {
    this->set_target_temperature_action_ = callback;
  }
  void set_set_target_temperature_low_action(void (*callback)(const float &)) {
    this->set_target_temperature_low_action_ = callback;
  }
  void set_set_target_temperature_high_action(void (*callback)(const float &)) {
    this->set_target_temperature_high_action_ = callback;
  }
  void set_set_target_humidity_action(void (*callback)(const float &)) { this->set_target_humidity_action_ = callback; }
  void set_set_fan_mode_action(void (*callback)(const climate::ClimateFanMode &)) {
    this->set_fan_mode_action_ = callback;
  }
  void set_set_custom_fan_mode_action(void (*callback)(const StringRef &)) {
    this->set_custom_fan_mode_action_ = callback;
  }
  void set_set_swing_mode_action(void (*callback)(const climate::ClimateSwingMode &)) {
    this->set_swing_mode_action_ = callback;
  }
  void set_set_preset_action(void (*callback)(const climate::ClimatePreset &)) { this->set_preset_action_ = callback; }
  void set_set_custom_preset_action(void (*callback)(const StringRef &)) { this->set_custom_preset_action_ = callback; }

  // Public so the climate.template.publish action and the initial_state codegen can set them.
  void set_target_temperature(float value) { this->target_temperature = value; }
  void set_target_temperature_low(float value) { this->target_temperature_low = value; }
  void set_target_temperature_high(float value) { this->target_temperature_high = value; }
  void set_target_humidity(float value) { this->target_humidity = value; }
  void set_mode(climate::ClimateMode mode);
  void set_swing_mode(climate::ClimateSwingMode mode);
  void set_fan_mode(climate::ClimateFanMode mode);
  void set_custom_fan_mode(const char *mode) { this->set_custom_fan_mode(StringRef(mode)); }
  void set_custom_fan_mode(StringRef mode);
  void set_preset(climate::ClimatePreset preset);
  void set_custom_preset(const char *preset) { this->set_custom_preset(StringRef(preset)); }
  void set_custom_preset(StringRef preset);

 protected:
  void control(const climate::ClimateCall &call) override;

  climate::ClimateTraits traits_;
  bool optimistic_{false};
  TemplateClimateRestoreMode restore_mode_{TemplateClimateRestoreMode::TEMPLATE_CLIMATE_RESTORE_MODE_NO_RESTORE};

  void (*set_mode_action_)(const climate::ClimateMode &){nullptr};
  void (*set_target_temperature_action_)(const float &){nullptr};
  void (*set_target_temperature_low_action_)(const float &){nullptr};
  void (*set_target_temperature_high_action_)(const float &){nullptr};
  void (*set_target_humidity_action_)(const float &){nullptr};
  void (*set_fan_mode_action_)(const climate::ClimateFanMode &){nullptr};
  void (*set_custom_fan_mode_action_)(const StringRef &){nullptr};
  void (*set_swing_mode_action_)(const climate::ClimateSwingMode &){nullptr};
  void (*set_preset_action_)(const climate::ClimatePreset &){nullptr};
  void (*set_custom_preset_action_)(const StringRef &){nullptr};
};

}  // namespace esphome::template_
