#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// The controls of a game controller, the same for every kind of controller
namespace esphome::usb_gamepad {

enum class Button : uint8_t {
  /// Cross on a DualShock 4
  BUTTON_A,
  /// Circle on a DualShock 4
  BUTTON_B,
  /// Square on a DualShock 4
  BUTTON_X,
  /// Triangle on a DualShock 4
  BUTTON_Y,
  BUTTON_LEFT_BUMPER,
  BUTTON_RIGHT_BUMPER,
  /// View on an Xbox One, Back on an Xbox 360, Share on a DualShock 4
  BUTTON_SELECT,
  /// Menu on an Xbox One, Start on an Xbox 360, Options on a DualShock 4
  BUTTON_START,
  BUTTON_LEFT_STICK,
  BUTTON_RIGHT_STICK,
  /// The button with the logo
  BUTTON_GUIDE,
  BUTTON_UP,
  BUTTON_DOWN,
  BUTTON_LEFT,
  BUTTON_RIGHT,
};
static constexpr size_t BUTTON_COUNT = 15;

/// Sticks are -32768 to 32767, right and down positive; triggers are 0 to 1023.
enum class Axis : uint8_t {
  AXIS_LEFT_X,
  AXIS_LEFT_Y,
  AXIS_RIGHT_X,
  AXIS_RIGHT_Y,
  AXIS_LEFT_TRIGGER,
  AXIS_RIGHT_TRIGGER,
};
static constexpr size_t AXIS_COUNT = 6;

struct GamepadState {
  std::array<int16_t, AXIS_COUNT> axes{};
  /// One bit for each Button
  uint16_t buttons{0};

  bool operator==(const GamepadState &) const = default;
};

constexpr uint16_t button_mask(Button button) { return 1U << static_cast<uint8_t>(button); }

/// Bit n of the report byte is the button at index n; 0 for a bit without a button
inline uint16_t map_buttons(uint8_t value, const std::array<uint16_t, 8> &map) {
  uint16_t buttons = 0;
  for (size_t i = 0; i < map.size(); i++) {
    if ((value & (1U << i)) != 0)
      buttons |= map[i];
  }
  return buttons;
}

/// An 8-bit trigger, scaled to the 10 bits of the Xbox One
inline int16_t scale_trigger(uint8_t value) { return static_cast<int16_t>(value * 1023 / 255); }

}  // namespace esphome::usb_gamepad
