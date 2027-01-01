#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/modem/power_key.h"

namespace esphome::modem::testing {

// Which of `presses` unanswered presses in a row are preceded by the switch-off hold
static std::vector<bool> holds_for(int presses) {
  std::vector<bool> holds;
  uint8_t press = 0;
  for (int i = 0; i < presses; i++) {
    press = next_power_key_press(press);
    holds.push_back(power_key_action(press, false) == PowerKeyAction::POWER_KEY_ACTION_HOLD_THEN_PRESS);
  }
  return holds;
}

TEST(ModemPowerKey, HoldOnlyAfterTheFourthPassFailed) {
  // The 3rd press stays short: a SIM7670G stuck in CMUX answers the pass after it
  EXPECT_EQ(holds_for(8), (std::vector<bool>{false, false, false, true, false, false, false, true}));
  EXPECT_EQ(power_key_action(1, false), PowerKeyAction::POWER_KEY_ACTION_PRESS);
}

TEST(ModemPowerKey, CountStartsOverAfterTheHold) {
  EXPECT_EQ(next_power_key_press(0), 1);
  EXPECT_EQ(next_power_key_press(3), 4);
  EXPECT_EQ(next_power_key_press(4), 1);
}

TEST(ModemPowerKey, NoPressOrHoldAfterADisableDuringASilentPass) {
  for (uint8_t press = 1; press <= POWER_KEY_OFF_EVERY; press++) {
    EXPECT_EQ(power_key_action(press, true), PowerKeyAction::POWER_KEY_ACTION_NONE);
  }
}

TEST(ModemPowerKey, BootWaitAfterADisableDuringTheHold) {
  EXPECT_EQ(power_key_action_after_hold(false), PowerKeyAction::POWER_KEY_ACTION_PRESS);
  EXPECT_EQ(power_key_action_after_hold(true), PowerKeyAction::POWER_KEY_ACTION_BOOT_WAIT);
}

}  // namespace esphome::modem::testing
