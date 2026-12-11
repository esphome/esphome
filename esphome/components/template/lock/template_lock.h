#pragma once

#include "esphome/core/component.h"
#include "esphome/core/automation.h"
#include "esphome/core/template_lambda.h"
#include "esphome/components/lock/lock.h"

namespace esphome::template_ {

class TemplateLock final : public lock::Lock, public Component {
 public:
  TemplateLock();

  void setup() override;
  void dump_config() override;

  template<typename F> void set_state_lambda(F &&f) { this->f_.set(std::forward<F>(f)); }
  void set_lock_action(TriggerTarget<> target) { this->lock_action_ = target; }
  void set_unlock_action(TriggerTarget<> target) { this->unlock_action_ = target; }
  void set_open_action(TriggerTarget<> target) { this->open_action_ = target; }
  void set_optimistic(bool optimistic) { this->optimistic_ = optimistic; }
  void loop() override;

  float get_setup_priority() const override;

 protected:
  void control(const lock::LockCall &call) override;
  void open_latch() override;

  TemplateLambda<lock::LockState> f_;
  bool optimistic_{false};
  TriggerTarget<> lock_action_;
  TriggerTarget<> unlock_action_;
  TriggerTarget<> open_action_;
  TriggerTarget<> prev_action_;
};

}  // namespace esphome::template_
