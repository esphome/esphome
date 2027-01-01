#pragma once

#include <cstddef>
#include <cstdint>

#include "gamepad.h"

// Reports of Xbox controllers. The formats follow the xpad driver of Linux; adapted from the usb_hid component of
// p1ngb4ck (https://github.com/p1ngb4ck/esphome).
namespace esphome::usb_gamepad {

/// Both return false for a report that does not hold the state of the controls.
bool parse_xbox_360(const uint8_t *data, size_t length, GamepadState &state);
/// The Xbox button has a report of its own, so its bit in `state` is kept.
bool parse_xbox_one(const uint8_t *data, size_t length, GamepadState &state);

}  // namespace esphome::usb_gamepad
