#pragma once

#include "esphome/core/optional.h"
#include "homematicip.h"

namespace esphome::homematicip {

// The relay of a device, for the entities that show and switch it

static constexpr uint8_t COMMAND_SET_LEVEL = 2;
static constexpr uint8_t LEVEL_ON = 200;  // In steps of 0.5 %
static constexpr uint8_t VALUE_TYPE_BINARY = 8;
static constexpr uint8_t VALUE_ON_MASK = 0xC0;

inline void set_relay(Device *device, bool state) {
  device->send_command({COMMAND_SET_LEVEL, device->command_channel(), state ? LEVEL_ON : uint8_t{0}});
}

/// Empty if the status does not include it.
inline optional<bool> find_relay_state(const Device *device, const Status &status) {
  auto value = status.find(VALUE_TYPE_BINARY, device->state_channel());
  if (value.empty() && status.is_reply())  // The answer to a command has only the other channel
    value = status.find(VALUE_TYPE_BINARY, device->command_channel());
  return value.empty() ? optional<bool>{} : (value[0] & VALUE_ON_MASK) != 0;
}

/// Whether the answer to a command does not confirm it. The hub ignores the result for any other status.
inline bool is_command_ignored(const Status &status, optional<bool> state) {
  return !status.message.empty() && !status.command.empty() && state != (status.command[2] != 0);
}

}  // namespace esphome::homematicip
