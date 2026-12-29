#include "xbox_protocol.h"

namespace esphome::usb_gamepad {

static constexpr uint8_t GIP_VIRTUAL_KEY = 0x07;
static constexpr uint8_t GIP_INPUT = 0x20;
static constexpr size_t XBOX_360_REPORT_SIZE = 14;
static constexpr size_t XBOX_ONE_REPORT_SIZE = 18;

static constexpr uint16_t button_mask(Button button) { return 1U << static_cast<uint8_t>(button); }
static constexpr uint16_t GUIDE_BUTTON = button_mask(Button::BUTTON_GUIDE);

static uint16_t read_u16(const uint8_t *data) { return data[0] | (data[1] << 8); }
static int16_t read_i16(const uint8_t *data) { return static_cast<int16_t>(read_u16(data)); }
/// The controllers count up as positive. ~x is -x - 1, so -32768 does not overflow.
static int16_t read_down(const uint8_t *data) { return static_cast<int16_t>(~read_i16(data)); }

/// Bit n of the report byte is the button at index n; 0 for a bit without a button
static uint16_t map_buttons(uint8_t value, const std::array<uint16_t, 8> &map) {
  uint16_t buttons = 0;
  for (size_t i = 0; i < map.size(); i++) {
    if ((value & (1U << i)) != 0)
      buttons |= map[i];
  }
  return buttons;
}

bool parse_xbox_360(const uint8_t *data, size_t length, GamepadState &state) {
  static constexpr std::array<uint16_t, 8> BYTE_2 = {
      button_mask(Button::BUTTON_UP),         button_mask(Button::BUTTON_DOWN),
      button_mask(Button::BUTTON_LEFT),       button_mask(Button::BUTTON_RIGHT),
      button_mask(Button::BUTTON_START),      button_mask(Button::BUTTON_SELECT),
      button_mask(Button::BUTTON_LEFT_STICK), button_mask(Button::BUTTON_RIGHT_STICK)};
  static constexpr std::array<uint16_t, 8> BYTE_3 = {button_mask(Button::BUTTON_LEFT_BUMPER),
                                                     button_mask(Button::BUTTON_RIGHT_BUMPER),
                                                     GUIDE_BUTTON,
                                                     0,
                                                     button_mask(Button::BUTTON_A),
                                                     button_mask(Button::BUTTON_B),
                                                     button_mask(Button::BUTTON_X),
                                                     button_mask(Button::BUTTON_Y)};
  if (length < XBOX_360_REPORT_SIZE || data[0] != 0x00)
    return false;
  state.buttons = map_buttons(data[2], BYTE_2) | map_buttons(data[3], BYTE_3);
  // 8 bits, scaled to the 10 bits of the later controllers
  const auto trigger = [](uint8_t value) { return static_cast<int16_t>((value << 2) | (value >> 6)); };
  state.axes = {read_i16(data + 6),   read_down(data + 8), read_i16(data + 10),
                read_down(data + 12), trigger(data[4]),    trigger(data[5])};
  return true;
}

bool parse_xbox_one(const uint8_t *data, size_t length, GamepadState &state) {
  static constexpr std::array<uint16_t, 8> BYTE_4 = {0,
                                                     0,
                                                     button_mask(Button::BUTTON_START),
                                                     button_mask(Button::BUTTON_SELECT),
                                                     button_mask(Button::BUTTON_A),
                                                     button_mask(Button::BUTTON_B),
                                                     button_mask(Button::BUTTON_X),
                                                     button_mask(Button::BUTTON_Y)};
  static constexpr std::array<uint16_t, 8> BYTE_5 = {
      button_mask(Button::BUTTON_UP),          button_mask(Button::BUTTON_DOWN),
      button_mask(Button::BUTTON_LEFT),        button_mask(Button::BUTTON_RIGHT),
      button_mask(Button::BUTTON_LEFT_BUMPER), button_mask(Button::BUTTON_RIGHT_BUMPER),
      button_mask(Button::BUTTON_LEFT_STICK),  button_mask(Button::BUTTON_RIGHT_STICK)};
  if (length >= 5 && data[0] == GIP_VIRTUAL_KEY) {
    state.buttons = (state.buttons & ~GUIDE_BUTTON) | ((data[4] & 0x03) != 0 ? GUIDE_BUTTON : 0);
    return true;
  }
  if (length < XBOX_ONE_REPORT_SIZE || data[0] != GIP_INPUT)
    return false;
  state.buttons = (state.buttons & GUIDE_BUTTON) | map_buttons(data[4], BYTE_4) | map_buttons(data[5], BYTE_5);
  state.axes = {read_i16(data + 10),
                read_down(data + 12),
                read_i16(data + 14),
                read_down(data + 16),
                static_cast<int16_t>(read_u16(data + 6) & 0x3FF),
                static_cast<int16_t>(read_u16(data + 8) & 0x3FF)};
  return true;
}

}  // namespace esphome::usb_gamepad
