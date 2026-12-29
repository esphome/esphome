#include "homematicip_light.h"

#include <utility>

namespace esphome::homematicip {

light::LightTraits HomematicIPLight::get_traits() {
  light::LightTraits traits;
  traits.set_supported_color_modes({light::ColorMode::ON_OFF});
  return traits;
}

void HomematicIPLight::update_state(light::LightState * /*state*/) {
  // The first call only sets the state at the start, which must not switch the relay
  this->has_command_ = std::exchange(this->is_set_up_, true);
}

void HomematicIPLight::write_state(light::LightState *state) {
  if (this->has_command_)
    set_relay(this->device_, state->remote_values.is_on());
}

bool HomematicIPLight::on_status(const Status &status) {
  const auto state = find_relay_state(this->device_, status);
  this->relay_state_ = state.value_or(this->relay_state_);
  const bool is_ignored = is_command_ignored(status, state);
  light::LightColorValues values = this->state_->remote_values;
  // Only a new state, as it ends a running effect
  if (values.is_on() != this->relay_state_ && (status.command.empty() || (status.is_answer && !is_ignored))) {
    values.set_state(this->relay_state_);
    this->state_->set_external_state(values);  // Does nothing if a new command follows
  }
  return is_ignored;
}

}  // namespace esphome::homematicip
