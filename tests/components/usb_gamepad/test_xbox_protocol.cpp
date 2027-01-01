#include <gtest/gtest.h>

#include <array>

#include "esphome/components/usb_gamepad/xbox_protocol.h"

namespace esphome::usb_gamepad::testing {

static constexpr uint16_t mask(Button button) { return 1U << static_cast<uint8_t>(button); }
static int16_t axis(const GamepadState &state, Axis axis) { return state.axes[static_cast<size_t>(axis)]; }

struct ButtonCase {
  size_t byte;
  uint8_t value;
  Button button;
};

using Xbox360Report = std::array<uint8_t, 20>;
using XboxOneReport = std::array<uint8_t, 18>;

static Xbox360Report xbox_360_report() { return {0x00, 0x14}; }
static XboxOneReport xbox_one_report() { return {0x20, 0x00, 0x01, 0x0E}; }

TEST(Xbox360, Buttons) {
  const ButtonCase cases[] = {
      {2, 0x01, Button::BUTTON_UP},          {2, 0x02, Button::BUTTON_DOWN},
      {2, 0x04, Button::BUTTON_LEFT},        {2, 0x08, Button::BUTTON_RIGHT},
      {2, 0x10, Button::BUTTON_START},       {2, 0x20, Button::BUTTON_SELECT},
      {2, 0x40, Button::BUTTON_LEFT_STICK},  {2, 0x80, Button::BUTTON_RIGHT_STICK},
      {3, 0x01, Button::BUTTON_LEFT_BUMPER}, {3, 0x02, Button::BUTTON_RIGHT_BUMPER},
      {3, 0x04, Button::BUTTON_GUIDE},       {3, 0x10, Button::BUTTON_A},
      {3, 0x20, Button::BUTTON_B},           {3, 0x40, Button::BUTTON_X},
      {3, 0x80, Button::BUTTON_Y},
  };
  for (const auto &c : cases) {
    auto report = xbox_360_report();
    report[c.byte] = c.value;
    GamepadState state;
    ASSERT_TRUE(parse_xbox_360(report.data(), report.size(), state));
    EXPECT_EQ(state.buttons, mask(c.button)) << "byte " << c.byte << " value " << int(c.value);
  }
}

TEST(Xbox360, SticksAndTriggers) {
  auto report = xbox_360_report();
  report[4] = 0xFF;
  report[5] = 0x80;
  // Left stick fully right and up, right stick fully left and down
  report[6] = 0xFF;
  report[7] = 0x7F;
  report[8] = 0xFF;
  report[9] = 0x7F;
  report[11] = 0x80;
  report[13] = 0x80;
  GamepadState state;
  ASSERT_TRUE(parse_xbox_360(report.data(), report.size(), state));
  EXPECT_EQ(axis(state, Axis::AXIS_LEFT_X), 32767);
  EXPECT_EQ(axis(state, Axis::AXIS_LEFT_Y), -32768);
  EXPECT_EQ(axis(state, Axis::AXIS_RIGHT_X), -32768);
  EXPECT_EQ(axis(state, Axis::AXIS_RIGHT_Y), 32767);
  EXPECT_EQ(axis(state, Axis::AXIS_LEFT_TRIGGER), 1023);
  EXPECT_EQ(axis(state, Axis::AXIS_RIGHT_TRIGGER), 513);
}

TEST(Xbox360, IgnoresOtherReports) {
  GamepadState state;
  state.buttons = mask(Button::BUTTON_A);
  auto report = xbox_360_report();
  EXPECT_FALSE(parse_xbox_360(report.data(), 13, state));
  // The answer to setting the LEDs
  report[0] = 0x01;
  EXPECT_FALSE(parse_xbox_360(report.data(), report.size(), state));
  EXPECT_EQ(state.buttons, mask(Button::BUTTON_A));
}

TEST(XboxOne, Buttons) {
  const ButtonCase cases[] = {
      {4, 0x04, Button::BUTTON_START},       {4, 0x08, Button::BUTTON_SELECT},
      {4, 0x10, Button::BUTTON_A},           {4, 0x20, Button::BUTTON_B},
      {4, 0x40, Button::BUTTON_X},           {4, 0x80, Button::BUTTON_Y},
      {5, 0x01, Button::BUTTON_UP},          {5, 0x02, Button::BUTTON_DOWN},
      {5, 0x04, Button::BUTTON_LEFT},        {5, 0x08, Button::BUTTON_RIGHT},
      {5, 0x10, Button::BUTTON_LEFT_BUMPER}, {5, 0x20, Button::BUTTON_RIGHT_BUMPER},
      {5, 0x40, Button::BUTTON_LEFT_STICK},  {5, 0x80, Button::BUTTON_RIGHT_STICK},
  };
  for (const auto &c : cases) {
    auto report = xbox_one_report();
    report[c.byte] = c.value;
    GamepadState state;
    ASSERT_TRUE(parse_xbox_one(report.data(), report.size(), state));
    EXPECT_EQ(state.buttons, mask(c.button)) << "byte " << c.byte << " value " << int(c.value);
  }
}

TEST(XboxOne, SticksAndTriggers) {
  auto report = xbox_one_report();
  report[6] = 0xFF;
  report[7] = 0x03;
  report[9] = 0x02;
  report[10] = 0xFF;
  report[11] = 0x7F;
  report[13] = 0x80;
  report[15] = 0x80;
  report[16] = 0xFF;
  report[17] = 0x7F;
  GamepadState state;
  ASSERT_TRUE(parse_xbox_one(report.data(), report.size(), state));
  EXPECT_EQ(axis(state, Axis::AXIS_LEFT_TRIGGER), 1023);
  EXPECT_EQ(axis(state, Axis::AXIS_RIGHT_TRIGGER), 512);
  EXPECT_EQ(axis(state, Axis::AXIS_LEFT_X), 32767);
  EXPECT_EQ(axis(state, Axis::AXIS_LEFT_Y), 32767);
  EXPECT_EQ(axis(state, Axis::AXIS_RIGHT_X), -32768);
  EXPECT_EQ(axis(state, Axis::AXIS_RIGHT_Y), -32768);
}

TEST(XboxOne, GuideButtonHasItsOwnReport) {
  GamepadState state;
  auto report = xbox_one_report();
  report[4] = 0x10;
  ASSERT_TRUE(parse_xbox_one(report.data(), report.size(), state));

  std::array<uint8_t, 6> guide = {0x07, 0x30, 0x02, 0x02, 0x01, 0x5B};
  ASSERT_TRUE(parse_xbox_one(guide.data(), guide.size(), state));
  EXPECT_EQ(state.buttons, mask(Button::BUTTON_A) | mask(Button::BUTTON_GUIDE));

  report[4] = 0;
  ASSERT_TRUE(parse_xbox_one(report.data(), report.size(), state));
  EXPECT_EQ(state.buttons, mask(Button::BUTTON_GUIDE));

  guide[4] = 0;
  ASSERT_TRUE(parse_xbox_one(guide.data(), guide.size(), state));
  EXPECT_EQ(state.buttons, 0);
}

TEST(XboxOne, IgnoresOtherReports) {
  GamepadState state;
  auto report = xbox_one_report();
  EXPECT_FALSE(parse_xbox_one(report.data(), 17, state));
  // Announces the controller
  report[0] = 0x02;
  EXPECT_FALSE(parse_xbox_one(report.data(), report.size(), state));
}

}  // namespace esphome::usb_gamepad::testing
