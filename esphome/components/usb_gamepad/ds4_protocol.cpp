#include "ds4_protocol.h"

namespace esphome::usb_gamepad {

static constexpr uint8_t DS4_INPUT = 0x01;
/// The report is 64 bytes; the motion sensors and the touchpad follow the controls
static constexpr size_t DS4_CONTROLS_SIZE = 10;

/// 8 bits with the middle at 128, scaled so that the middle is 0 and both ends are reached
static int16_t scale_stick(uint8_t value) {
  const int offset = value - 128;
  return static_cast<int16_t>(offset < 0 ? offset * 256 : offset * 32767 / 127);
}

/// The direction pad counts clockwise from up in steps of 45 degrees; 8 is released
static uint16_t map_hat(uint8_t hat) {
  uint16_t buttons = 0;
  if (hat == 7 || hat <= 1)
    buttons |= button_mask(Button::BUTTON_UP);
  if (hat >= 1 && hat <= 3)
    buttons |= button_mask(Button::BUTTON_RIGHT);
  if (hat >= 3 && hat <= 5)
    buttons |= button_mask(Button::BUTTON_DOWN);
  if (hat >= 5 && hat <= 7)
    buttons |= button_mask(Button::BUTTON_LEFT);
  return buttons;
}

bool parse_ds4(const uint8_t *data, size_t length, GamepadState &state) {
  // The low half of byte 5 is the direction pad
  static constexpr std::array<uint16_t, 8> BYTE_5 = {0,
                                                     0,
                                                     0,
                                                     0,
                                                     button_mask(Button::BUTTON_X),
                                                     button_mask(Button::BUTTON_A),
                                                     button_mask(Button::BUTTON_B),
                                                     button_mask(Button::BUTTON_Y)};
  // Bits 2 and 3 say that a trigger is pressed, which the axes tell too
  static constexpr std::array<uint16_t, 8> BYTE_6 = {button_mask(Button::BUTTON_LEFT_BUMPER),
                                                     button_mask(Button::BUTTON_RIGHT_BUMPER),
                                                     0,
                                                     0,
                                                     button_mask(Button::BUTTON_SELECT),
                                                     button_mask(Button::BUTTON_START),
                                                     button_mask(Button::BUTTON_LEFT_STICK),
                                                     button_mask(Button::BUTTON_RIGHT_STICK)};
  if (length < DS4_CONTROLS_SIZE || data[0] != DS4_INPUT)
    return false;
  state.buttons = map_hat(data[5] & 0x0F) | map_buttons(data[5], BYTE_5) | map_buttons(data[6], BYTE_6);
  // The other bits of byte 7 are the click of the touchpad and a counter
  if ((data[7] & 0x01) != 0)
    state.buttons |= button_mask(Button::BUTTON_GUIDE);
  state.axes = {scale_stick(data[1]), scale_stick(data[2]),   scale_stick(data[3]),
                scale_stick(data[4]), scale_trigger(data[8]), scale_trigger(data[9])};
  return true;
}

}  // namespace esphome::usb_gamepad
