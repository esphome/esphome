#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace esphome::usb_hid {

/// Boot keyboard report: modifiers, a reserved byte and six key codes. A boot mouse report is shorter.
static constexpr size_t REPORT_SIZE = 8;
static constexpr size_t MIN_MOUSE_REPORT_SIZE = 3;

using Report = std::array<uint8_t, REPORT_SIZE>;

// Key codes of the HID usage page "Keyboard"
static constexpr uint8_t KEY_A = 0x04;
static constexpr uint8_t KEY_CAPS_LOCK = 0x39;
static constexpr uint8_t KEY_NUM_LOCK = 0x53;
static constexpr uint8_t KEY_LEFT_CONTROL = 0xE0;

// Lock keys that are on, as in the LED report of a boot keyboard
static constexpr uint8_t LOCK_NUM = 0x01;
static constexpr uint8_t LOCK_CAPS = 0x02;

/// The ASCII character of a key on a US keyboard, 0 when it has none
uint8_t key_to_ascii(uint8_t key, uint8_t modifiers, uint8_t locks);

/** Call on_change(key, pressed) for each difference between two keyboard reports.
 *
 * Keys are released before others are pressed, and a modifier changes before the keys that are pressed with it.
 */
template<typename F> void compare_keyboard_reports(const Report &last, const Report &report, F &&on_change) {
  static constexpr size_t FIRST_KEY = 2;
  for (size_t i = FIRST_KEY; i != REPORT_SIZE; i++) {
    if (last[i] != 0 && std::find(report.begin() + FIRST_KEY, report.end(), last[i]) == report.end())
      on_change(last[i], false);
  }
  const uint8_t changed = last[0] ^ report[0];
  for (uint8_t bit = 0; bit != 8; bit++) {
    if ((changed & (1U << bit)) != 0)
      on_change(static_cast<uint8_t>(KEY_LEFT_CONTROL + bit), (report[0] & (1U << bit)) != 0);
  }
  for (size_t i = FIRST_KEY; i != REPORT_SIZE; i++) {
    if (report[i] != 0 && std::find(last.begin() + FIRST_KEY, last.end(), report[i]) == last.end())
      on_change(report[i], true);
  }
}

/// Too many keys at once: every key code is an error code from 1 to 3
inline bool is_rollover_error(const Report &report) { return report[2] > 0 && report[2] < KEY_A; }

}  // namespace esphome::usb_hid
