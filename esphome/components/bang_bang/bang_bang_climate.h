#pragma once

#include "esphome/core/component.h"
#include "esphome/core/automation.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::bang_bang {

struct BangBangClimateTargetTempConfig {
 public:
  BangBangClimateTargetTempConfig();
  BangBangClimateTargetTempConfig(float default_temperature_low, float default_temperature_high);

  float default_temperature_low{NAN};
  float default_temperature_high{NAN};
};

class BangBangClimate final : public climate::Climate, public Component {
  SUB_SENSOR(temperature)
  SUB_SENSOR(humidity)

 public:
  BangBangClimate();
  void setup() override;
  void dump_config() override;

  void set_supports_cool(bool supports_cool) { this->supports_cool_ = supports_cool; }
  void set_supports_heat(bool supports_heat) { this->supports_heat_ = supports_heat; }
  void set_normal_config(const BangBangClimateTargetTempConfig &normal_config) { this->normal_config_ = normal_config; }
  void set_away_config(const BangBangClimateTargetTempConfig &away_config);

  void set_idle_action(TriggerTarget<> target) { this->idle_action_ = target; }
  void set_cool_action(TriggerTarget<> target) { this->cool_action_ = target; }
  void set_heat_action(TriggerTarget<> target) { this->heat_action_ = target; }

 protected:
  /// Override control to change settings of the climate device.
  void control(const climate::ClimateCall &call) override;
  /// Change the away setting, will reset target temperatures to defaults.
  void change_away_(bool away);
  /// Return the traits of this controller.
  climate::ClimateTraits traits() override;

  /// Re-compute the state of this climate controller.
  void compute_state_();

  /// Switch the climate device to the given climate mode.
  void switch_to_action_(climate::ClimateAction action);

  /** The trigger to call when the controller should switch to idle mode.
   *
   * In idle mode, the controller is assumed to have both heating and cooling disabled.
   */
  TriggerTarget<> idle_action_;
  /** The trigger to call when the controller should switch to cooling mode.
   */
  TriggerTarget<> cool_action_;
  /** The trigger to call when the controller should switch to heating mode.
   */
  TriggerTarget<> heat_action_;
  /** The action that was previously active.
   *
   * This is so that the previous action can be stopped before enabling a new one.
   */
  TriggerTarget<> prev_action_;

  /** Whether the controller supports cooling/heating
   *
   * A false value for this attribute means that the controller has no respective action
   * (for example a thermostat, where only heating and not-heating is possible).
   */
  bool supports_cool_{false};
  bool supports_heat_{false};

  bool supports_away_{false};

  BangBangClimateTargetTempConfig normal_config_{};
  BangBangClimateTargetTempConfig away_config_{};
};

}  // namespace esphome::bang_bang
