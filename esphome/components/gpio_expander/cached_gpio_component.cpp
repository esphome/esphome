#include "cached_gpio_component.h"

namespace esphome::gpio_expander {

void InterruptExpanderComponent::setup_interrupt_pin_() {
  // Polling mode enables the loop in pin_mode() for the first input; interrupt mode from the ISR.
  this->disable_loop();
  if (!setup_wake_interrupt(this->interrupt_pin_, this, gpio::INTERRUPT_FALLING_EDGE))
    return;
  // An INT line already low at attach gives no falling edge, so read the inputs now
  if (!this->interrupt_pin_->digital_read())
    this->enable_loop();
}

// Input changes that straddle the read leave INT asserted without a new falling edge, so keep looping
// until the line is released or the expander would keep stale state forever.
void InterruptExpanderComponent::disable_loop_when_released_() {
  if (this->interrupt_pin_->digital_read())
    this->disable_loop();
}

}  // namespace esphome::gpio_expander
