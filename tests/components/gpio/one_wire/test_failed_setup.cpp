#ifdef USE_HOST
#include <gtest/gtest.h>
#include "esphome/components/gpio/one_wire/gpio_one_wire.h"
#include "esphome/core/gpio.h"

namespace esphome::gpio::testing {

TEST(GPIOOneWireBusTest, FailedSetupDoesNotAccessPinOnExplicitAddress) {
  GPIOOneWireBus bus;
  bus.mark_failed();

  EXPECT_FALSE(bus.select(0x2800000000000000ULL));
  EXPECT_FALSE(bus.skip());
}

TEST(GPIOOneWireBusTest, InvertedPinFailsSetupBeforeExplicitAddressRead) {
  InternalGPIOPin pin;
  pin.set_pin(1);
  pin.set_inverted(true);
  GPIOOneWireBus bus;
  bus.set_pin(&pin);
  bus.setup();

  EXPECT_TRUE(bus.is_failed());
  EXPECT_FALSE(bus.select(0x2800000000000000ULL));
}

}  // namespace esphome::gpio::testing
#endif  // USE_HOST
