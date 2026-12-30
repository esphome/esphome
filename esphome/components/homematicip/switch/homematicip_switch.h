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
    // The hub takes the result only for an answer
    if (value.empty())  // Then it does not confirm the command either
      return !status.message.empty() && !status.command.empty();
    const uint8_t state = value[0] & VALUE_ON_MASK;
    this->publish_state(state != 0);
    if (status.command.empty())
      return false;
    // Also whether it turns itself off, as it may have been on before. If a timer runs already, the answer cannot show
    // whether the new time was ignored.
    const uint8_t on = status.command.size() > 3 ? VALUE_ON_FOR_SOME_TIME : VALUE_ON;
    return state != (status.command[2] != 0 ? on : 0);
  }

 protected:
  static constexpr uint8_t VALUE_TYPE_BINARY = 8;
  static constexpr uint8_t VALUE_ON_MASK = 0xC0;
  static constexpr uint8_t VALUE_ON = 0x40;
  static constexpr uint8_t VALUE_ON_FOR_SOME_TIME = 0xC0;

  void write_state(bool state) override {
    this->device_->send_command({COMMAND_SET_LEVEL, this->device_->command_channel(), state ? LEVEL_ON : uint8_t{0}});
  }

  Device *const device_;
};

}  // namespace esphome::homematicip
