#include <gtest/gtest.h>

#include "../common.h"

namespace esphome::cs5460a {

// DS487F5 3.6: full scale is +-250 mV on the current channel with the 10x PGA and +-50 mV with the 50x PGA.
// Half of full scale in IRMS is 125 mV or 25 mV, with 1 mV/A that is 125 A or 25 A.
TEST(CS5460AFullScaleTest, CurrentWithPga10x) {
  CS5460ATestAccess f(CS5460A_PGA_GAIN_10X);
  f.measure(0x800000, 0);
  EXPECT_NEAR(f.current.state, 125.0f, 0.01f);
}

TEST(CS5460AFullScaleTest, CurrentWithPga50x) {
  CS5460ATestAccess f(CS5460A_PGA_GAIN_50X);
  f.measure(0x800000, 0);
  EXPECT_NEAR(f.current.state, 25.0f, 0.01f);
}

// Energy over a 4000-sample cycle of 0x1F4000 is a quarter of full-scale power (2048000 * 4096 / 4000 / 2^23):
// 0.25 * 250 mV * 50 mV / (1 mV/A * 1 mV/V) is 3125 W with the 50x PGA.
TEST(CS5460AFullScaleTest, PowerWithPga50x) {
  CS5460ATestAccess f(CS5460A_PGA_GAIN_50X);
  f.measure(0x800000, 0x1F4000);
  EXPECT_NEAR(f.power.state, 3125.0f, 0.5f);
}

TEST(CS5460AFullScaleTest, PowerWithPga10x) {
  CS5460ATestAccess f(CS5460A_PGA_GAIN_10X);
  f.measure(0x800000, 0x1F4000);
  EXPECT_NEAR(f.power.state, 15625.0f, 0.5f);
}

// The EOUT pulse rate at full-scale inputs, in 1/32 Hz: 250 mV * 50 mV / (1e-6 * 10 Wh * 3600 s) is 0.3472 Hz
TEST(CS5460AFullScaleTest, PulseRateWithPga50x) {
  CS5460ATestAccess f(CS5460A_PGA_GAIN_50X);
  f.measure(0, 0);
  EXPECT_EQ(f.spi.registers[REG_PULSE_RATE], 11u);
}

}  // namespace esphome::cs5460a
