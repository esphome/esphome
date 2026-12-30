#pragma once

#include "esphome/components/number/number.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"
#include "esphome/core/template_lambda.h"
#include "esphome/components/template/set_action.h"

namespace esphome::template_ {

class TemplateNumber final : public number::Number, public PollingComponent {
 public:
  template<typename F> void set_template(F &&f) { this->f_.set(std::forward<F>(f)); }

  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

#ifdef USE_TEMPLATE_NUMBER_SET_ACTION
  void set_set_action(SetAction<float>::Fn fn) { this->set_action_.set(fn); }
#endif
  void set_optimistic(bool optimistic) { optimistic_ = optimistic; }
  void set_initial_value(float initial_value) { initial_value_ = initial_value; }
  void set_restore_value(bool restore_value) { this->restore_value_ = restore_value; }

 protected:
  void control(float value) override;
  bool optimistic_{false};
  bool restore_value_{false};
  float initial_value_{NAN};
#ifdef USE_TEMPLATE_NUMBER_SET_ACTION
  SetAction<float> set_action_;
#endif
  TemplateLambda<float> f_;

#ifdef USE_TEMPLATE_NUMBER_PREFERENCES
  ESPPreferenceObject pref_;
#endif
};

}  // namespace esphome::template_
