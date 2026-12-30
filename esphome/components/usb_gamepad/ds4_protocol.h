#pragma once

#include <cstddef>
#include <cstdint>

#include "gamepad.h"

// Reports of the DualShock 4 over USB. The format follows the hid-playstation driver of Linux.
namespace esphome::usb_gamepad {

/// Returns false for a report that does not hold the state of the controls.
bool parse_ds4(const uint8_t *data, size_t length, GamepadState &state);

}  // namespace esphome::usb_gamepad
