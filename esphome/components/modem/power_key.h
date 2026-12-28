#pragma once

#include <cstdint>

// When the power key is held long enough to switch the modem off; free of esp_modem so it runs in host unit tests
namespace esphome::modem {

// A SIM7670G stuck in CMUX after an ESP restart out of PPP answers only the 4th probe pass, so the hold that switches
// off a hung modem comes after that pass has failed too, before the 4th press in a row without an answer
static constexpr uint8_t POWER_KEY_OFF_EVERY = 4;

enum class PowerKeyAction : uint8_t {
  POWER_KEY_ACTION_NONE,  // the modem is being disabled or the device is shutting down, so it stays switched off
  POWER_KEY_ACTION_PRESS,
  POWER_KEY_ACTION_HOLD_THEN_PRESS,  // switch a hung modem off first
  POWER_KEY_ACTION_BOOT_WAIT,        // no press, but wait for the boot a hold may have started
};

/// The number of the next press, 1 to POWER_KEY_OFF_EVERY, after `presses` presses in a row without an answer
constexpr uint8_t next_power_key_press(uint8_t presses) { return presses % POWER_KEY_OFF_EVERY + 1; }

/// What a probe pass that found the modem silent does with the key for the press numbered `press`; `stopping` is set
/// once the modem is to be disabled or the device is shutting down
constexpr PowerKeyAction power_key_action(uint8_t press, bool stopping) {
  if (stopping)
    return PowerKeyAction::POWER_KEY_ACTION_NONE;
  return press == POWER_KEY_OFF_EVERY ? PowerKeyAction::POWER_KEY_ACTION_HOLD_THEN_PRESS
                                      : PowerKeyAction::POWER_KEY_ACTION_PRESS;
}

/// What follows the hold: the press, or once `stopping` is set, only the boot wait, since the hold also switches on
/// a modem that was off
constexpr PowerKeyAction power_key_action_after_hold(bool stopping) {
  return stopping ? PowerKeyAction::POWER_KEY_ACTION_BOOT_WAIT : PowerKeyAction::POWER_KEY_ACTION_PRESS;
}

}  // namespace esphome::modem
