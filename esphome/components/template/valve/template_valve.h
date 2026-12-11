#pragma once

#include "esphome/core/component.h"
#include "esphome/core/automation.h"
#include "esphome/core/template_lambda.h"
#include "esphome/components/valve/valve.h"

namespace esphome::template_ {

enum TemplateValveRestoreMode : uint8_t {
  VALVE_NO_RESTORE,
  VALVE_RESTORE,
  VALVE_RESTORE_AND_CALL,
};

class TemplateValve final : public valve::Valve, public Component {
 public:
  TemplateValve();

  template<typename F> void set_state_lambda(F &&f) { this->state_f_.set(std::forward<F>(f)); }
  void set_open_action(TriggerTarget<> target) { this->open_action_ = target; }
  void set_close_action(TriggerTarget<> target) { this->close_action_ = target; }
  void set_stop_action(TriggerTarget<> target) { this->stop_action_ = target; }
  void set_toggle_action(TriggerTarget<> target) { this->toggle_action_ = target; }
  void set_position_action(TriggerTarget<float> target) { this->position_action_ = target; }
  void set_optimistic(bool optimistic) { this->optimistic_ = optimistic; }
  void set_assumed_state(bool assumed_state) { this->assumed_state_ = assumed_state; }
  void set_has_stop(bool has_stop) { this->has_stop_ = has_stop; }
  void set_has_position(bool has_position) { this->has_position_ = has_position; }
  void set_has_toggle(bool has_toggle) { this->has_toggle_ = has_toggle; }
  void set_restore_mode(TemplateValveRestoreMode restore_mode) { restore_mode_ = restore_mode; }

  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override;

 protected:
  void control(const valve::ValveCall &call) override;
  valve::ValveTraits get_traits() override;
  void stop_prev_action_();

  TemplateLambda<float> state_f_;
  TriggerTarget<> open_action_;
  TriggerTarget<> close_action_;
  TriggerTarget<> stop_action_;
  TriggerTarget<> toggle_action_;
  TriggerTarget<> prev_command_action_;
  TriggerTarget<float> position_action_;
  TemplateValveRestoreMode restore_mode_{VALVE_NO_RESTORE};
  bool assumed_state_{false};
  bool optimistic_{false};
  bool has_stop_{false};
  bool has_toggle_{false};
  bool has_position_{false};
};

}  // namespace esphome::template_
