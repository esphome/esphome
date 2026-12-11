#pragma once

#include "esphome/core/component.h"
#include "esphome/core/automation.h"
#include "esphome/core/template_lambda.h"
#include "esphome/components/switch/switch.h"

namespace esphome::template_ {

class TemplateSwitch final : public switch_::Switch, public Component {
 public:
  TemplateSwitch();

  void setup() override;
  void dump_config() override;

  template<typename F> void set_state_lambda(F &&f) { this->f_.set(std::forward<F>(f)); }
  void set_turn_on_action(TriggerTarget<> target) { this->turn_on_action_ = target; }
  void set_turn_off_action(TriggerTarget<> target) { this->turn_off_action_ = target; }
  void set_optimistic(bool optimistic) { this->optimistic_ = optimistic; }
  void set_assumed_state(bool assumed_state) { this->assumed_state_ = assumed_state; }
  void loop() override;

  float get_setup_priority() const override;

 protected:
  bool assumed_state() override;

  void write_state(bool state) override;

  TemplateLambda<bool> f_;
  // Codegen only emits these setters to turn them on
  bool optimistic_{false};
  bool assumed_state_{false};
  TriggerTarget<> turn_on_action_;
  TriggerTarget<> turn_off_action_;
  TriggerTarget<> prev_action_;
};

}  // namespace esphome::template_
