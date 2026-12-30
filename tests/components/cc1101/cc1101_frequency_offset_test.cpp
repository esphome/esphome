#ifdef USE_HOST
#include "cc1101_test_helpers.h"

#include <cmath>
#include <limits>
#include <utility>

namespace esphome::cc1101::testing {

static int8_t offset(const RadioHardware &hw) {
  return static_cast<int8_t>(hw.regs[static_cast<uint8_t>(Register::FSCTRL0)]);
}

// In steps of 26 MHz / 2^14. A lambda can return more than the register holds.
TEST(CC1101FrequencyOffset, IsWrittenInStepsOfTheRegister) {
  static constexpr float INF = std::numeric_limits<float>::infinity();
  RadioHardware hw;
  hw.radio.call();
  for (const auto &[hz, steps] : {std::pair{58000.0f, 37}, {-12000.0f, -8}, {0.0f, 0}, {INF, 127}, {-INF, -128}}) {
    hw.radio.set_frequency_offset(hz);
    EXPECT_EQ(offset(hw), steps) << hz;
    EXPECT_EQ(hw.state, State::RX);
  }
}

TEST(CC1101FrequencyOffset, IsKeptIfTheNewOneIsNotANumber) {
  RadioHardware hw;
  hw.radio.call();
  hw.radio.set_frequency_offset(58000);
  hw.radio.set_frequency_offset(NAN);
  EXPECT_EQ(offset(hw), 37);
}

TEST(CC1101FrequencyOffset, IsWrittenDuringTheSetup) {
  RadioHardware hw;
  hw.radio.set_frequency_offset(58000);
  hw.radio.call();
  EXPECT_EQ(offset(hw), 37);
}

TEST(CC1101FrequencyOffset, DoesNotWakeTheRadio) {
  RadioHardware hw;
  hw.radio.call();
  hw.radio.power_down();
  hw.radio.set_frequency_offset(58000);
  EXPECT_EQ(hw.state, State::SLEEP);
  hw.radio.wake_up();
  EXPECT_EQ(offset(hw), 37);
}

TEST(CC1101FrequencyOffset, StaysWhenTheFrequencyChanges) {
  RadioHardware hw;
  hw.radio.call();
  hw.radio.set_frequency_offset(58000);
  hw.radio.set_frequency(869.525e6f);
  EXPECT_EQ(offset(hw), 37);
}

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
