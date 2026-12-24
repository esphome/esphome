#pragma once

#include "esphome/components/switch/switch.h"
#include "homematicip.h"

namespace esphome::homematicip {

/// The HmIP-BSM and its Bosch twin, which have one relay.
class LightSwitch final : public Device {
 public:
  using Device::Device;
  /// Sent as soon as possible. The switch entity changes when the device confirms it.
  void set_relay(bool on);
  SUB_SWITCH(relay)

 protected:
  Message make_message(Task task, uint8_t sequence) override;
  bool receive_status(std::span<const uint8_t> status, Task task) override;
  void command_accepted() override { PUBLISH_STATE(this->relay_switch_, this->sent_); }

  bool target_{false};
  /// With the last command
  bool sent_{false};
};

}  // namespace esphome::homematicip
