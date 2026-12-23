#include "template_valve.h"
#include "esphome/core/log.h"

namespace esphome::template_ {

using namespace esphome::valve;

ESPHOME_LOG_TAG(TAG, "template.valve");

TemplateValve::TemplateValve() = default;

void TemplateValve::setup() {
#ifdef USE_VALVE_PREFERENCES
  switch (this->restore_mode_) {
    case VALVE_NO_RESTORE:
      break;
    case VALVE_RESTORE: {
      auto restore = this->restore_state_();
      if (restore.has_value())
        restore->apply(this);
      break;
    }
    case VALVE_RESTORE_AND_CALL: {
      auto restore = this->restore_state_();
      if (restore.has_value()) {
        restore->to_call(this).perform();
      }
      break;
    }
  }
#endif
  if (!this->state_f_.has_value())
    this->disable_loop();
}

void TemplateValve::loop() {
  bool changed = false;

  auto s = this->state_f_();
  if (s.has_value()) {
    auto pos = clamp(*s, 0.0f, 1.0f);
    if (pos != this->position) {
      this->position = pos;
      changed = true;
    }
  }

  if (changed)
    this->publish_state();
}

float TemplateValve::get_setup_priority() const { return setup_priority::HARDWARE; }

void TemplateValve::dump_config() {
  LOG_VALVE("", "Template Valve", this);
  ESP_LOGCONFIG(TAG,
                "  Has position: %s\n"
                "  Optimistic: %s",
                YESNO(this->has_position_), YESNO(this->optimistic_));
}

void TemplateValve::control(const ValveCall &call) {
  if (call.get_stop()) {
    this->run_command_(this->stop_action_);
    this->publish_state();
  }
  if (call.get_toggle().has_value()) {
    this->run_command_(this->toggle_action_);
    this->publish_state();
  }
  auto pos_val = call.get_position();
  if (pos_val.has_value()) {
    auto pos = *pos_val;
    if (pos == VALVE_OPEN) {
      this->run_command_(this->open_action_);
    } else if (pos == VALVE_CLOSED) {
      this->run_command_(this->close_action_);
    } else {
      this->run_command_({});
      this->position_action_.trigger(pos);
    }

    if (this->optimistic_) {
      this->position = pos;
    }
  }

  this->publish_state();
}

ValveTraits TemplateValve::get_traits() {
  auto traits = ValveTraits();
  traits.set_is_assumed_state(this->assumed_state_);
  traits.set_supports_stop(this->stop_action_.has_value());
  traits.set_supports_toggle(this->toggle_action_.has_value());
  traits.set_supports_position(this->has_position_);
  return traits;
}

// An empty action only stops the previous command
void TemplateValve::run_command_(TriggerTarget<> action) {
  this->prev_command_action_.stop_action();
  this->prev_command_action_ = {};
  action.trigger();
  this->prev_command_action_ = action;
}

}  // namespace esphome::template_
