#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// The controls of a game controller, the same for every kind of controller
namespace esphome::usb_gamepad {

enum class Button : uint8_t {
  BUTTON_A,
  BUTTON_B,
  BUTTON_X,
  BUTTON_Y,
  BUTTON_LEFT_BUMPER,
  BUTTON_RIGHT_BUMPER,
  /// View on an Xbox One, Back on an Xbox 360
  BUTTON_SELECT,
  /// Menu on an Xbox One, Start on an Xbox 360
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
};

}  // namespace esphome::usb_gamepad
