#pragma once

#include "esphome/core/optional.h"
#include "homematicip.h"

namespace esphome::homematicip {

// The relay of a device, for the entities that show and switch it

static constexpr uint8_t VALUE_TYPE_BINARY = 8;
static constexpr uint8_t VALUE_ON_MASK = 0xC0;
static constexpr uint8_t VALUE_ON = 0x40;
static constexpr uint8_t VALUE_ON_FOR_SOME_TIME = 0xC0;

inline void set_relay(Device *device, bool state) {
  device->send_command({COMMAND_SET_LEVEL, device->command_channel(), state ? LEVEL_ON : uint8_t{0}});
}

/// Whether it is on, and whether it turns itself off: 0, VALUE_ON or VALUE_ON_FOR_SOME_TIME. Empty if the status does
/// not include it.
inline optional<uint8_t> find_relay_state(const Device *device, const Status &status) {
  auto value = status.find(VALUE_TYPE_BINARY, device->state_channel());
  if (value.empty() && status.is_reply())  // The answer to a command has only the other channel
    value = status.find(VALUE_TYPE_BINARY, device->command_channel());
  return value.empty() ? optional<uint8_t>{} : uint8_t(value[0] & VALUE_ON_MASK);
}

/// Whether someone used the button of the device. It also reports by itself when its timer turned it off.
inline bool is_switched_by_hand(const Status &status, uint8_t last, optional<uint8_t> state) {
  return state.has_value() && status.is_new_report && last != VALUE_ON_FOR_SOME_TIME && (*state != 0) != (last != 0);
}

/// Whether the answer to a command does not confirm it. The hub ignores the result for any other status.
inline bool is_command_ignored(const Status &status, optional<uint8_t> state) {
  if (status.message.empty() || status.command.empty())
    return false;
  // Also whether it turns itself off, as it may have been on before. If a timer runs already, the answer cannot show
  // whether the new time was ignored.
  const uint8_t on = status.command.size() > 3 ? VALUE_ON_FOR_SOME_TIME : VALUE_ON;
  return state != (status.command[2] != 0 ? on : 0);
}

}  // namespace esphome::homematicip
