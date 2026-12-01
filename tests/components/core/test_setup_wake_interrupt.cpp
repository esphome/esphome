#include <gtest/gtest.h>

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"

namespace esphome::core::testing {
namespace {

// A pin on an I/O expander: is_internal() keeps GPIOPin's false
class ExpanderPin : public GPIOPin {
 public:
  void setup() override { this->setups++; }
  void pin_mode(gpio::Flags /*flags*/) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_INPUT; }
  bool digital_read() override { return false; }
  void digital_write(bool /*value*/) override {}

  int setups{0};
};

}  // namespace

TEST(SetupWakeInterrupt, NullPinIsIgnored) {
  Component component;
  EXPECT_FALSE(setup_wake_interrupt(nullptr, &component, gpio::INTERRUPT_RISING_EDGE));
}

TEST(SetupWakeInterrupt, ExpanderPinIsSetUpWithoutInterrupt) {
  Component component;
  ExpanderPin pin;
  EXPECT_FALSE(setup_wake_interrupt(&pin, &component, gpio::INTERRUPT_FALLING_EDGE));
  EXPECT_EQ(pin.setups, 1);
}

TEST(SetupWakeInterrupt, InternalPinAttachesTheInterrupt) {
  Component component;
  InternalGPIOPin pin;
  pin.set_pin(4);
  pin.set_flags(gpio::FLAG_INPUT);
  EXPECT_TRUE(setup_wake_interrupt(&pin, &component, gpio::INTERRUPT_RISING_EDGE));
}

}  // namespace esphome::core::testing
