#pragma once

#include "esphome/components/homematicip/homematicip.h"
#include "esphome/components/switch/switch.h"

namespace esphome::homematicip {

/// The relay of a device. Publishes a new state when the device confirms it.
class HomematicIPSwitch final : public switch_::Switch {
 public:
  explicit HomematicIPSwitch(Device *device) : device_(device) {}

  bool on_status(const Status &status) {
    auto value = status.find(VALUE_TYPE_BINARY, this->device_->state_channel());
    if (value.empty() && status.is_reply())  // The answer to a command has only the other channel
      value = status.find(VALUE_TYPE_BINARY, this->device_->command_channel());
    const bool state = !value.empty() && (value[0] & VALUE_ON_MASK) != 0;
    if (!value.empty())
      this->publish_state(state);
    // An answer without the state does not confirm the command either
    return status.is_answer && !status.message.empty() && !status.command.empty() &&
           (value.empty() || state != (status.command[2] != 0));
  }

 protected:
  static constexpr uint8_t COMMAND_SET_LEVEL = 2;
  static constexpr uint8_t LEVEL_ON = 200;  // In steps of 0.5 %
  static constexpr uint8_t VALUE_TYPE_BINARY = 8;
  static constexpr uint8_t VALUE_ON_MASK = 0xC0;

  void write_state(bool state) override {
    this->device_->send_command({COMMAND_SET_LEVEL, this->device_->command_channel(), state ? LEVEL_ON : uint8_t{0}});
  }

  Device *const device_;
};

}  // namespace esphome::homematicip
