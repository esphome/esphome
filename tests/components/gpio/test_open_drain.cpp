#ifdef USE_HOST
#include <gtest/gtest.h>
#include "esphome/core/gpio.h"

namespace esphome::gpio::testing {

TEST(OpenDrainPinTest, HostSimulatesPhysicalLowAndRelease) {
  InternalGPIOPin pin;
  pin.set_pin(1);
  ASSERT_TRUE(pin.setup_open_drain(true));
  auto isr = pin.to_isr();
  EXPECT_TRUE(isr.open_drain_read());
  isr.open_drain_pull_low();
  EXPECT_FALSE(isr.open_drain_read());
  isr.open_drain_release();
  EXPECT_TRUE(isr.open_drain_read());
}

TEST(OpenDrainPinTest, InvertedPinDoesNotChangeHardware) {
  InternalGPIOPin pin;
  pin.set_pin(1);
  pin.set_inverted(true);
  pin.set_flags(gpio::FLAG_OUTPUT);
  EXPECT_FALSE(pin.setup_open_drain(true));
  EXPECT_FALSE(pin.setup_open_drain(false));
  EXPECT_EQ(pin.get_flags(), gpio::FLAG_OUTPUT);
}

}  // namespace esphome::gpio::testing
#endif  // USE_HOST
