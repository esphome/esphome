#ifdef USE_HOST
#include "cc1101_test_helpers.h"

namespace esphome::cc1101::testing {

static constexpr uint8_t ADC_RETENTION_MASK = 0x40;

struct FilterBandwidth {
  float bandwidth;
  uint8_t test2;
  uint8_t test1;
  uint8_t adc_retention;
};

static void expect_registers(const RadioHardware &hw, const FilterBandwidth &expected) {
  EXPECT_EQ(hw.regs[static_cast<uint8_t>(Register::TEST2)], expected.test2);
  EXPECT_EQ(hw.regs[static_cast<uint8_t>(Register::TEST1)], expected.test1);
  EXPECT_EQ(hw.regs[static_cast<uint8_t>(Register::FIFOTHR)] & ADC_RETENTION_MASK, expected.adc_retention);
}

class CC1101FilterBandwidth : public ::testing::TestWithParam<FilterBandwidth> {};

TEST_P(CC1101FilterBandwidth, SelectsTheTestRegistersAtSetup) {
  RadioHardware hw;
  hw.radio.set_filter_bandwidth(GetParam().bandwidth);
  hw.radio.call();
  expect_registers(hw, GetParam());
}

TEST_P(CC1101FilterBandwidth, SelectsTheTestRegistersAtRuntime) {
  RadioHardware hw;
  // Start on the other side of the limit
  hw.radio.set_filter_bandwidth(GetParam().adc_retention != 0 ? 812000.0f : 58000.0f);
  hw.radio.call();
  hw.radio.set_filter_bandwidth(GetParam().bandwidth);
  expect_registers(hw, GetParam());
}

// 330 kHz is set as 325 kHz, the first bandwidth that keeps the reset values. 270 kHz is the next one below it.
INSTANTIATE_TEST_SUITE_P(Bandwidths, CC1101FilterBandwidth,
                         ::testing::Values(FilterBandwidth{58000.0f, 0x81, 0x35, ADC_RETENTION_MASK},
                                           FilterBandwidth{203000.0f, 0x81, 0x35, ADC_RETENTION_MASK},
                                           FilterBandwidth{270000.0f, 0x81, 0x35, ADC_RETENTION_MASK},
                                           FilterBandwidth{325000.0f, 0x88, 0x31, 0},
                                           FilterBandwidth{330000.0f, 0x88, 0x31, 0},
                                           FilterBandwidth{812000.0f, 0x88, 0x31, 0}));

TEST(CC1101FilterBandwidthSleep, ChangeWhileAsleepIsWrittenOnWakeUp) {
  RadioHardware hw;
  hw.radio.set_filter_bandwidth(812000.0f);
  hw.radio.call();
  hw.radio.power_down();
  hw.radio.set_filter_bandwidth(58000.0f);
  EXPECT_EQ(hw.state, State::SLEEP);
  hw.radio.wake_up();
  expect_registers(hw, {58000.0f, 0x81, 0x35, ADC_RETENTION_MASK});
}

}  // namespace esphome::cc1101::testing
#endif  // USE_HOST
