#include <gtest/gtest.h>

#include <string>

#include "esphome/components/usb_hid/boot_protocol.h"

namespace esphome::usb_hid::testing {

static constexpr uint8_t LEFT_SHIFT = 0x02;
static constexpr uint8_t RIGHT_SHIFT = 0x20;
static constexpr uint8_t LEFT_CONTROL = 0x01;
static constexpr uint8_t RIGHT_ALT = 0x40;

TEST(BootProtocol, KeyToAscii) {
  struct {
    uint8_t key;
    uint8_t modifiers;
    char expected;
  } const cases[] = {
      {0x04, 0, 'a'},
      {0x1D, 0, 'z'},
      {0x04, LEFT_SHIFT, 'A'},
      {0x1D, RIGHT_SHIFT, 'Z'},
      {0x1E, 0, '1'},
      {0x26, 0, '9'},
      {0x27, 0, '0'},
      {0x1E, LEFT_SHIFT, '!'},
      {0x27, LEFT_SHIFT, ')'},
      {0x28, 0, '\r'},
      {0x29, 0, '\x1B'},
      {0x2A, 0, '\b'},
      {0x2B, 0, '\t'},
      {0x2C, 0, ' '},
      {0x2D, 0, '-'},
      {0x2D, LEFT_SHIFT, '_'},
      {0x31, 0, '\\'},
      {0x33, LEFT_SHIFT, ':'},
      {0x34, LEFT_SHIFT, '"'},
      {0x35, 0, '`'},
      {0x38, 0, '/'},
      {0x38, LEFT_SHIFT, '?'},
      {0x54, 0, '/'},
      {0x58, 0, '\r'},
      {0x59, 0, '1'},
      {0x62, 0, '0'},
      {0x63, 0, '.'},
      {0x39, 0, 0},
      {0x3A, 0, 0},
      {0x53, 0, 0},
      {0x64, 0, 0},
      {0x00, 0, 0},
      {0x04, LEFT_CONTROL, 0},
      {0x04, RIGHT_ALT | LEFT_SHIFT, 0},
  };
  for (const auto &c : cases) {
    EXPECT_EQ(key_to_ascii(c.key, c.modifiers, LOCK_NUM), static_cast<uint8_t>(c.expected))
        << "key " << static_cast<int>(c.key) << " modifiers " << static_cast<int>(c.modifiers);
  }
}

TEST(BootProtocol, LockKeys) {
  EXPECT_EQ(key_to_ascii(0x04, 0, LOCK_CAPS), 'A');
  EXPECT_EQ(key_to_ascii(0x04, LEFT_SHIFT, LOCK_CAPS), 'a');
  EXPECT_EQ(key_to_ascii(0x1E, 0, LOCK_CAPS), '1');  // Letters only
  EXPECT_EQ(key_to_ascii(0x59, 0, LOCK_CAPS), 0);    // Keypad 1 without Num Lock
  EXPECT_EQ(key_to_ascii(0x63, 0, 0), 0);
  EXPECT_EQ(key_to_ascii(0x57, 0, 0), '+');  // The other keys of the keypad do not change
  EXPECT_EQ(key_to_ascii(0x58, 0, 0), '\r');
}

static std::string changes(const Report &last, const Report &report) {
  std::string result;
  compare_keyboard_reports(last, report, [&result](uint8_t key, bool pressed) {
    result += (pressed ? "+" : "-") + std::to_string(key) + " ";  // NOLINT
  });
  return result;
}

TEST(BootProtocol, CompareKeyboardReports) {
  struct {
    Report last;
    Report report;
    const char *expected;
  } const cases[] = {
      {{}, {}, ""},
      {{}, {0, 0, 4}, "+4 "},
      {{0, 0, 4}, {0, 0, 4}, ""},
      {{0, 0, 4, 5}, {0, 0, 5}, "-4 "},      // The other key moves to the front
      {{0, 0, 4}, {0, 0, 5}, "-4 +5 "},      // Released before pressed
      {{}, {LEFT_SHIFT, 0, 4}, "+225 +4 "},  // The modifier before its key
      {{LEFT_SHIFT, 0, 4}, {}, "-4 -225 "},  // And after it
      {{LEFT_SHIFT}, {RIGHT_SHIFT}, "-225 +229 "},
      {{RIGHT_SHIFT}, {LEFT_SHIFT}, "-229 +225 "},
      {{}, {0, 9, 4, 5, 6, 7, 8, 9}, "+4 +5 +6 +7 +8 +9 "},  // The second byte is reserved
  };
  for (const auto &c : cases)
    EXPECT_EQ(changes(c.last, c.report), c.expected);
}

TEST(BootProtocol, RolloverError) {
  EXPECT_TRUE(is_rollover_error({0, 0, 1, 1, 1, 1, 1, 1}));
  EXPECT_FALSE(is_rollover_error({0, 0, 4}));
  EXPECT_FALSE(is_rollover_error({}));
}

TEST(BootProtocol, RolloverKeepsKeysAndChangesModifiers) {
  const Report last{LEFT_SHIFT, 0, 4, 5, 6, 7, 8, 9};
  Report report{RIGHT_ALT, 0, 1, 1, 1, 1, 1, 1};
  replace_rollover_error(last, report);
  EXPECT_EQ(report, (Report{RIGHT_ALT, 0, 4, 5, 6, 7, 8, 9}));
  EXPECT_EQ(changes(last, report), "-225 +230 ");

  report = {0, 0, 4};
  replace_rollover_error(last, report);
  EXPECT_EQ(report, (Report{0, 0, 4}));
}

}  // namespace esphome::usb_hid::testing
