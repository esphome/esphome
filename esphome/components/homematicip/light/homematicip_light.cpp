#include "homematicip_light.h"

#include <utility>

namespace esphome::homematicip {

light::LightTraits HomematicIPLight::get_traits() {
  light::LightTraits traits;
  traits.set_supported_color_modes({light::ColorMode::ON_OFF});
  return traits;
}

void HomematicIPLight::update_state(light::LightState * /*state*/) {
  // The first call after setup_state() only sets the state at the start, which must not switch the relay
  this->has_command_ = std::exchange(this->is_set_up_, this->state_ != nullptr);
}

void HomematicIPLight::write_state(light::LightState *state) {
  if (!this->has_command_)
    return;
  bool is_on;
  state->current_values_as_binary(&is_on);
  set_relay(this->device_, is_on);
}

bool HomematicIPLight::on_status(const Status &status) {
  const auto state = find_relay_state(this->device_, status);
  const bool is_dropped = is_switched_by_hand(status, this->relay_state_, state) &&
                          this->device_->drop_limited_command() && status.is_waiting;
  if (state.has_value())
    this->relay_state_ = *state;
  const bool is_ignored = is_command_ignored(status, state);
  if (status.command.empty() || is_dropped || (status.is_answer && !is_ignored)) {
    light::LightColorValues values = this->state_->remote_values;
    values.set_state(this->relay_state_ != 0);
    this->state_->set_external_state(values);  // Does nothing during a flash or before a new command
  }
  return is_ignored;
}

}  // namespace esphome::homematicip
