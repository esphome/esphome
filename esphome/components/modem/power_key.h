#pragma once

#include <cstdint>

// When the power key is held long enough to switch the modem off; free of esp_modem so it runs in host unit tests
namespace esphome::modem {

// A SIM7670G stuck in CMUX after an ESP restart out of PPP answers only the 4th probe pass, so the hold that switches
// off a hung modem comes after that pass has failed too, before the 4th press in a row without an answer
static constexpr uint8_t POWER_KEY_OFF_EVERY = 4;

/// The number of the next press, 1 to POWER_KEY_OFF_EVERY, after `presses` presses in a row without an answer
constexpr uint8_t next_power_key_press(uint8_t presses) { return presses % POWER_KEY_OFF_EVERY + 1; }

/// Whether the press numbered `press` is preceded by the hold that switches the modem off
constexpr bool power_key_hold_before(uint8_t press) { return press == POWER_KEY_OFF_EVERY; }

}  // namespace esphome::modem
