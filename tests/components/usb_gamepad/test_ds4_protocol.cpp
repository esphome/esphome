#include <gtest/gtest.h>

#include <array>

#include "esphome/components/usb_gamepad/ds4_protocol.h"

namespace esphome::usb_gamepad::testing {

using DS4Report = std::array<uint8_t, 64>;

/// Nothing pressed, sticks in the middle
static DS4Report ds4_report() { return {0x01, 0x80, 0x80, 0x80, 0x80, 0x08}; }

TEST(DualShock4, NothingPressed) {
  GamepadState state;
  state.buttons = button_mask(Button::BUTTON_A);
  state.axes.fill(1);
  auto report = ds4_report();
  // The counter and the click of the touchpad are not buttons
  report[7] = 0xFE;
  ASSERT_TRUE(parse_ds4(report.data(), report.size(), state));
  EXPECT_EQ(state.buttons, 0);
  EXPECT_EQ(state.axes, (std::array<int16_t, AXIS_COUNT>{}));
}

TEST(DualShock4, Buttons) {
  static constexpr uint16_t UP = button_mask(Button::BUTTON_UP);
  static constexpr uint16_t DOWN = button_mask(Button::BUTTON_DOWN);
  static constexpr uint16_t LEFT = button_mask(Button::BUTTON_LEFT);
  static constexpr uint16_t RIGHT = button_mask(Button::BUTTON_RIGHT);
  const struct {
    size_t byte;
    uint8_t value;
    uint16_t buttons;
  } cases[] = {
      {5, 0x00, UP},
      {5, 0x01, UP | RIGHT},
      {5, 0x02, RIGHT},
      {5, 0x03, DOWN | RIGHT},
      {5, 0x04, DOWN},
      {5, 0x05, DOWN | LEFT},
      {5, 0x06, LEFT},
      {5, 0x07, UP | LEFT},
      {5, 0x18, button_mask(Button::BUTTON_X)},
      {5, 0x28, button_mask(Button::BUTTON_A)},
      {5, 0x48, button_mask(Button::BUTTON_B)},
      {5, 0x88, button_mask(Button::BUTTON_Y)},
      {6, 0x01, button_mask(Button::BUTTON_LEFT_BUMPER)},
      {6, 0x02, button_mask(Button::BUTTON_RIGHT_BUMPER)},
      {6, 0x0C, 0},
      {6, 0x10, button_mask(Button::BUTTON_SELECT)},
      {6, 0x20, button_mask(Button::BUTTON_START)},
      {6, 0x40, button_mask(Button::BUTTON_LEFT_STICK)},
      {6, 0x80, button_mask(Button::BUTTON_RIGHT_STICK)},
      {7, 0x01, button_mask(Button::BUTTON_GUIDE)},
  };
  for (const auto &c : cases) {
    auto report = ds4_report();
    report[c.byte] = c.value;
    GamepadState state;
    ASSERT_TRUE(parse_ds4(report.data(), report.size(), state));
    EXPECT_EQ(state.buttons, c.buttons) << "byte " << c.byte << " value " << int(c.value);
  }
}

TEST(DualShock4, SticksAndTriggers) {
  auto report = ds4_report();
  // Left stick fully right and up, right stick fully left and down
  report[1] = 0xFF;
  report[2] = 0x00;
  report[3] = 0x00;
  report[4] = 0xFF;
  report[8] = 0xFF;
  report[9] = 0x80;
  GamepadState state;
  ASSERT_TRUE(parse_ds4(report.data(), report.size(), state));
  EXPECT_EQ(state.axes, (std::array<int16_t, AXIS_COUNT>{32767, -32768, -32768, 32767, 1023, 513}));
}

TEST(DualShock4, IgnoresOtherReports) {
  GamepadState state;
  auto report = ds4_report();
  EXPECT_FALSE(parse_ds4(report.data(), 9, state));
  // The longer report that is used over Bluetooth
  report[0] = 0x11;
  EXPECT_FALSE(parse_ds4(report.data(), report.size(), state));
}

}  // namespace esphome::usb_gamepad::testing
