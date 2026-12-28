#include "boot_protocol.h"

namespace esphome::usb_hid {

static constexpr uint8_t KEY_1 = 0x1E;
static constexpr uint8_t KEY_ENTER = 0x28;
static constexpr uint8_t KEY_KEYPAD_SLASH = 0x54;
static constexpr uint8_t KEY_KEYPAD_1 = 0x59;
static constexpr uint8_t MODIFIERS_SHIFT = 0x22;
static constexpr uint8_t MODIFIERS_NO_CHARACTER = 0xDD;  // Control, Alt and GUI

// US layout, from KEY_1, KEY_ENTER and KEY_KEYPAD_SLASH
static constexpr char DIGITS_SHIFTED[] = "!@#$%^&*()";
static constexpr char SYMBOLS[] = "\r\x1B\b\t -=[]\\\\;'`,./";
static constexpr char SYMBOLS_SHIFTED[] = "\r\x1B\b\t _+{}||:\"~<>?";
static constexpr char KEYPAD[] = "/*-+\r1234567890.";

uint8_t key_to_ascii(uint8_t key, uint8_t modifiers, uint8_t locks) {
  if ((modifiers & MODIFIERS_NO_CHARACTER) != 0)
    return 0;
  const bool shift = (modifiers & MODIFIERS_SHIFT) != 0;
  if (key >= KEY_A && key < KEY_1) {
    const bool caps_lock = (locks & LOCK_CAPS) != 0;
    return (shift != caps_lock ? 'A' : 'a') + (key - KEY_A);
  }
  if (key >= KEY_1 && key < KEY_ENTER) {
    const uint8_t index = key - KEY_1;
    return shift ? DIGITS_SHIFTED[index] : '0' + (index + 1) % 10;
  }
  if (key >= KEY_ENTER && key < KEY_ENTER + sizeof(SYMBOLS) - 1)
    return (shift ? SYMBOLS_SHIFTED : SYMBOLS)[key - KEY_ENTER];
  // Without Num Lock, the digits and the point of the keypad are Home, the arrows and so on
  if (key >= KEY_KEYPAD_1 && (locks & LOCK_NUM) == 0)
    return 0;
  if (key >= KEY_KEYPAD_SLASH && key < KEY_KEYPAD_SLASH + sizeof(KEYPAD) - 1)
    return KEYPAD[key - KEY_KEYPAD_SLASH];
  return 0;
}

}  // namespace esphome::usb_hid
