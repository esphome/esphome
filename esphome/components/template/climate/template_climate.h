#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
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
  template<typename T> using SetAction = void (*)(const T &);

  template<typename T> static void call_(SetAction<T> action, const T &value) {
    if (action != nullptr)
      action(value);
  }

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
#ifdef USE_TEMPLATE_CLIMATE_SET_MODE_ACTION
  void set_set_mode_action(SetAction<climate::ClimateMode> action) { this->set_mode_action_ = action; }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_ACTION
  void set_set_target_temperature_action(SetAction<float> action) { this->set_target_temperature_action_ = action; }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_LOW_ACTION
  void set_set_target_temperature_low_action(SetAction<float> action) {
    this->set_target_temperature_low_action_ = action;
  }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_HIGH_ACTION
  void set_set_target_temperature_high_action(SetAction<float> action) {
    this->set_target_temperature_high_action_ = action;
  }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_HUMIDITY_ACTION
  void set_set_target_humidity_action(SetAction<float> action) { this->set_target_humidity_action_ = action; }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_FAN_MODE_ACTION
  void set_set_fan_mode_action(SetAction<climate::ClimateFanMode> action) { this->set_fan_mode_action_ = action; }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_CUSTOM_FAN_MODE_ACTION
  void set_set_custom_fan_mode_action(SetAction<StringRef> action) { this->set_custom_fan_mode_action_ = action; }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_SWING_MODE_ACTION
  void set_set_swing_mode_action(SetAction<climate::ClimateSwingMode> action) { this->set_swing_mode_action_ = action; }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_PRESET_ACTION
  void set_set_preset_action(SetAction<climate::ClimatePreset> action) { this->set_preset_action_ = action; }
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_CUSTOM_PRESET_ACTION
  void set_set_custom_preset_action(SetAction<StringRef> action) { this->set_custom_preset_action_ = action; }
#endif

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

#ifdef USE_TEMPLATE_CLIMATE_SET_MODE_ACTION
  SetAction<climate::ClimateMode> set_mode_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_ACTION
  SetAction<float> set_target_temperature_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_LOW_ACTION
  SetAction<float> set_target_temperature_low_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_TEMPERATURE_HIGH_ACTION
  SetAction<float> set_target_temperature_high_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_TARGET_HUMIDITY_ACTION
  SetAction<float> set_target_humidity_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_FAN_MODE_ACTION
  SetAction<climate::ClimateFanMode> set_fan_mode_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_CUSTOM_FAN_MODE_ACTION
  SetAction<StringRef> set_custom_fan_mode_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_SWING_MODE_ACTION
  SetAction<climate::ClimateSwingMode> set_swing_mode_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_PRESET_ACTION
  SetAction<climate::ClimatePreset> set_preset_action_{nullptr};
#endif
#ifdef USE_TEMPLATE_CLIMATE_SET_CUSTOM_PRESET_ACTION
  SetAction<StringRef> set_custom_preset_action_{nullptr};
#endif
};

}  // namespace esphome::template_
