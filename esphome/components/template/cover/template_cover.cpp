#include "template_cover.h"
#include "esphome/core/log.h"

namespace esphome::template_ {

using namespace esphome::cover;

ESPHOME_LOG_TAG(TAG, "template.cover");

TemplateCover::TemplateCover() = default;
void TemplateCover::setup() {
#ifdef USE_COVER_PREFERENCES
  switch (this->restore_mode_) {
    case COVER_NO_RESTORE:
      break;
    case COVER_RESTORE: {
      auto restore = this->restore_state_();
      if (restore.has_value())
        restore->apply(this);
      break;
    }
    case COVER_RESTORE_AND_CALL: {
      auto restore = this->restore_state_();
      if (restore.has_value()) {
        restore->to_call(this).perform();
      }
      break;
    }
  }
#endif
  if (!this->state_f_.has_value() && !this->tilt_f_.has_value())
    this->disable_loop();
}
void TemplateCover::loop() {
  bool changed = false;

  auto s = this->state_f_();
  if (s.has_value()) {
    auto pos = clamp(*s, 0.0f, 1.0f);
    if (pos != this->position) {
      this->position = pos;
      changed = true;
    }
  }

  auto tilt = this->tilt_f_();
  if (tilt.has_value()) {
    auto tilt_val = clamp(*tilt, 0.0f, 1.0f);
    if (tilt_val != this->tilt) {
      this->tilt = tilt_val;
      changed = true;
    }
  }

  if (changed)
    this->publish_state();
}
float TemplateCover::get_setup_priority() const { return setup_priority::HARDWARE; }
void TemplateCover::dump_config() { LOG_COVER("", "Template Cover", this); }
void TemplateCover::control(const CoverCall &call) {
  if (call.get_stop()) {
    this->run_command_(this->stop_action_);
    this->publish_state();
  }
  if (call.get_stop_tilt()) {
    this->tilt_action_.stop_action();
    this->stop_tilt_action_.stop_action();
    this->stop_tilt_action_.trigger();
  }
  if (call.get_toggle().has_value()) {
    this->run_command_(this->toggle_action_);
    this->publish_state();
  }
  auto pos_val = call.get_position();
  if (pos_val.has_value()) {
    auto pos = *pos_val;
    if (pos == COVER_OPEN) {
      this->run_command_(this->open_action_);
    } else if (pos == COVER_CLOSED) {
      this->run_command_(this->close_action_);
    } else {
      this->run_command_({});
      this->position_action_.trigger(pos);
    }

    if (this->optimistic_) {
      this->position = pos;
    }
  }

  auto tilt_val = call.get_tilt();
  if (tilt_val.has_value()) {
    auto tilt = *tilt_val;
    this->stop_tilt_action_.stop_action();
    this->tilt_action_.trigger(tilt);

    if (this->optimistic_) {
      this->tilt = tilt;
    }
  }

  this->publish_state();
}
CoverTraits TemplateCover::get_traits() {
  auto traits = CoverTraits();
  traits.set_is_assumed_state(this->assumed_state_);
  traits.set_supports_stop(this->stop_action_.has_value());
  traits.set_supports_toggle(this->toggle_action_.has_value());
  traits.set_supports_position(this->has_position_);
  traits.set_supports_tilt(this->tilt_action_.has_value());
  traits.set_supports_stop_tilt(this->stop_tilt_action_.has_value());
  return traits;
}
// An empty action only stops the previous command
void TemplateCover::run_command_(TriggerTarget<> action) {
  this->position_action_.stop_action();
  this->prev_command_action_.stop_action();
  this->prev_command_action_ = {};
  action.trigger();
  this->prev_command_action_ = action;
}

}  // namespace esphome::template_
