#pragma once

#include "esphome/components/homematicip/relay.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"

namespace esphome::homematicip {

/// A lamp that a device switches. It shows a command at once, and the last reported state again if the command is lost.
class HomematicIPLight final : public light::LightOutput {
 public:
  explicit HomematicIPLight(Device *device) : device_(device) {}

  light::LightTraits get_traits() override;
  void setup_state(light::LightState *state) override { this->state_ = state; }
  void update_state(light::LightState *state) override;
  void write_state(light::LightState *state) override;
  bool on_status(const Status &status);

 protected:
  Device *const device_;
  light::LightState *state_{nullptr};
  bool relay_state_{false};  // As last reported
  bool is_set_up_{false};
  bool has_command_{false};
};

}  // namespace esphome::homematicip
