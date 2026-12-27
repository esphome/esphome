#pragma once

#include "esphome/core/defines.h"

#ifdef USE_DATETIME_DATETIME

#include "esphome/components/datetime/datetime_entity.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/core/time.h"
#include "esphome/core/template_lambda.h"
#include "esphome/components/template/set_action.h"

namespace esphome::template_ {

class TemplateDateTime final : public datetime::DateTimeEntity, public PollingComponent {
 public:
  template<typename F> void set_template(F &&f) { this->f_.set(std::forward<F>(f)); }

  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

#ifdef USE_TEMPLATE_DATETIME_SET_ACTION
  void set_set_action(SetAction<ESPTime>::Fn fn) { this->set_action_.set(fn); }
#endif
  void set_optimistic(bool optimistic) { this->optimistic_ = optimistic; }

  void set_initial_value(ESPTime initial_value) { this->initial_value_ = initial_value; }
  void set_restore_value(bool restore_value) { this->restore_value_ = restore_value; }

 protected:
  void control(const datetime::DateTimeCall &call) override;

  bool optimistic_{false};
  ESPTime initial_value_{};
  bool restore_value_{false};
#ifdef USE_TEMPLATE_DATETIME_SET_ACTION
  SetAction<ESPTime> set_action_;
#endif
  TemplateLambda<ESPTime> f_;

#ifdef USE_TEMPLATE_DATETIME_PREFERENCES
  ESPPreferenceObject pref_;
#endif
};

}  // namespace esphome::template_

#endif  // USE_DATETIME_DATETIME
