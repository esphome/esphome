#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/modem/power_key.h"

namespace esphome::modem::testing {

// Which of the presses in a row without an answer are preceded by the hold that switches the modem off
static std::vector<bool> holds_for(int presses) {
  std::vector<bool> holds;
  uint8_t press = 0;
  for (int i = 0; i < presses; i++) {
    press = next_power_key_press(press);
    holds.push_back(power_key_hold_before(press));
  }
  return holds;
}

TEST(ModemPowerKey, HoldOnlyAfterTheFourthPassFailed) {
  // A SIM7670G stuck in CMUX answers the 4th probe pass, which comes after the 3rd press: that press stays short
  EXPECT_EQ(holds_for(8), (std::vector<bool>{false, false, false, true, false, false, false, true}));
}

TEST(ModemPowerKey, CountStartsOverAfterTheHold) {
  EXPECT_EQ(next_power_key_press(0), 1);
  EXPECT_EQ(next_power_key_press(3), 4);
  EXPECT_EQ(next_power_key_press(4), 1);
}

}  // namespace esphome::modem::testing
