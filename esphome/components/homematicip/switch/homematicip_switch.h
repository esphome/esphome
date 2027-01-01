#pragma once

#include "esphome/components/homematicip/relay.h"
#include "esphome/components/switch/switch.h"

namespace esphome::homematicip {

/// The relay of a device. Publishes a new state when the device confirms it.
class HomematicIPSwitch final : public switch_::Switch {
 public:
  explicit HomematicIPSwitch(Device *device) : device_(device) {}

  bool on_status(const Status &status) {
    const auto state = find_relay_state(this->device_, status);
    if (state.has_value())
      this->publish_state(*state != 0);
    return is_command_ignored(status, state);
  }

 protected:
  void write_state(bool state) override { set_relay(this->device_, state); }

  Device *const device_;
};

}  // namespace esphome::homematicip
