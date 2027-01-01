#pragma once

#include <cstdint>

// Free of esp_modem so host unit tests can include it
namespace esphome::modem {

// The switch-off hold comes before the 4th press in a row: a SIM7670G stuck in CMUX after an ESP restart out of PPP
// answers only the 4th probe pass
static constexpr uint8_t POWER_KEY_OFF_EVERY = 4;

enum class PowerKeyAction : uint8_t {
  POWER_KEY_ACTION_NONE,  // disabling or shutting down
  POWER_KEY_ACTION_PRESS,
  POWER_KEY_ACTION_HOLD_THEN_PRESS,  // switch a hung modem off first
  POWER_KEY_ACTION_BOOT_WAIT,        // no press, but wait for the boot a hold may have started
};

/// The next press number, 1 to POWER_KEY_OFF_EVERY, after `presses` unanswered presses in a row
constexpr uint8_t next_power_key_press(uint8_t presses) { return presses % POWER_KEY_OFF_EVERY + 1; }

/// What a silent probe pass does for press number `press`; `stopping` means disabling or shutting down
constexpr PowerKeyAction power_key_action(uint8_t press, bool stopping) {
  if (stopping)
    return PowerKeyAction::POWER_KEY_ACTION_NONE;
  return press == POWER_KEY_OFF_EVERY ? PowerKeyAction::POWER_KEY_ACTION_HOLD_THEN_PRESS
                                      : PowerKeyAction::POWER_KEY_ACTION_PRESS;
}

/// What follows the hold; when `stopping`, only the boot wait, since the hold also switches on a modem that was off
constexpr PowerKeyAction power_key_action_after_hold(bool stopping) {
  return stopping ? PowerKeyAction::POWER_KEY_ACTION_BOOT_WAIT : PowerKeyAction::POWER_KEY_ACTION_PRESS;
}

}  // namespace esphome::modem
