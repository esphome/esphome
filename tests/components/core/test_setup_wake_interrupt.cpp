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

class WakeComponent : public Component {
 public:
  bool wake_requested() const { return this->pending_enable_loop_; }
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

// The host pin records its handler so a test can fire it; other platforms only compile this file for clang-tidy
#ifdef USE_HOST
TEST(SetupWakeInterrupt, InternalPinWakesTheComponentOnInterrupt) {
  WakeComponent component;
  WakeComponent other;
  host::HostGPIOPin pin;
  pin.set_pin(4);
  pin.set_flags(gpio::FLAG_INPUT);
  EXPECT_TRUE(setup_wake_interrupt(&pin, &component, gpio::INTERRUPT_RISING_EDGE));
  EXPECT_EQ(pin.get_interrupt_type(), gpio::INTERRUPT_RISING_EDGE);
  EXPECT_FALSE(component.wake_requested());
  pin.trigger_interrupt();
  EXPECT_TRUE(component.wake_requested());
  EXPECT_FALSE(other.wake_requested());
}

TEST(SetupWakeInterrupt, AttachOnlyWakesTheComponentOnInterrupt) {
  WakeComponent component;
  host::HostGPIOPin pin;
  pin.set_pin(5);
  pin.set_flags(gpio::FLAG_INPUT);
  pin.setup();
  attach_wake_interrupt(&pin, &component, gpio::INTERRUPT_FALLING_EDGE);
  EXPECT_EQ(pin.get_interrupt_type(), gpio::INTERRUPT_FALLING_EDGE);
  pin.trigger_interrupt();
  EXPECT_TRUE(component.wake_requested());
}
#endif  // USE_HOST

}  // namespace esphome::core::testing
