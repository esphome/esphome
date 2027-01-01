#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace esphome::usb_hid {

/// Boot keyboard report: modifiers, a reserved byte and six key codes. A boot mouse report is shorter.
static constexpr size_t REPORT_SIZE = 8;
static constexpr size_t MIN_MOUSE_REPORT_SIZE = 3;
/// The first key code in a keyboard report
static constexpr size_t FIRST_KEY = 2;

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
 * Everything is released before anything is pressed, and modifiers are released after the keys and pressed before them.
 */
template<typename F> void compare_keyboard_reports(const Report &last, const Report &report, F &&on_change) {
  for (size_t i = FIRST_KEY; i != REPORT_SIZE; i++) {
    if (last[i] != 0 && std::find(report.begin() + FIRST_KEY, report.end(), last[i]) == report.end())
      on_change(last[i], false);
  }
  const uint8_t changed = last[0] ^ report[0];
  for (const bool pressed : {false, true}) {
    for (uint8_t bit = 0; bit != 8; bit++) {
      if ((changed & (1U << bit)) != 0 && ((report[0] & (1U << bit)) != 0) == pressed)
        on_change(static_cast<uint8_t>(KEY_LEFT_CONTROL + bit), pressed);
    }
  }
  for (size_t i = FIRST_KEY; i != REPORT_SIZE; i++) {
    if (report[i] != 0 && std::find(last.begin() + FIRST_KEY, last.end(), report[i]) == last.end())
      on_change(report[i], true);
  }
}

/// Too many keys at once: every key code is an error code from 1 to 3
inline bool is_rollover_error(const Report &report) { return report[FIRST_KEY] > 0 && report[FIRST_KEY] < KEY_A; }

/// With too many keys at once only the modifiers are valid, so keep the keys of the last report
inline void replace_rollover_error(const Report &last, Report &report) {
  if (is_rollover_error(report))
    std::copy(last.begin() + FIRST_KEY, last.end(), report.begin() + FIRST_KEY);
}

}  // namespace esphome::usb_hid
