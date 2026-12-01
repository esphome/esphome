#include "esphome/core/gpio.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {

#ifdef USE_ESP8266
void log_pin(const char *tag, const __FlashStringHelper *prefix, GPIOPin *pin) {
  if (pin == nullptr)
    return;
  // %s reads flash on ESP8266, so the prefix needs no RAM copy
  log_pin_with_prefix(tag, reinterpret_cast<const char *>(prefix), pin);
}
#else
void log_pin(const char *tag, const char *prefix, GPIOPin *pin) {
  if (pin == nullptr)
    return;
  log_pin_with_prefix(tag, prefix, pin);
}
#endif

void pulse_pin(GPIOPin *pin, bool level, uint32_t width_us) {
  pin->digital_write(level);
  if (width_us != 0)
    delayMicroseconds(width_us);
  pin->digital_write(!level);
}

namespace internal {
void pulse_reset_ms(GPIOPin *pin, uint32_t high_before_ms, uint32_t low_ms, uint32_t high_after_ms) {
  if (pin == nullptr)
    return;
  pin->setup();
  const uint32_t waits[] = {high_before_ms, low_ms, high_after_ms};
  // Level for each step is high, low, high; a zero high_before_ms skips the first step
  for (size_t i = high_before_ms == 0; i < 3; i++) {
    pin->digital_write(i != 1);
    delay(waits[i]);
  }
}
}  // namespace internal

void setup_output_pin(GPIOPin *pin, bool level) {
  if (pin == nullptr)
    return;
  pin->setup();
  pin->digital_write(level);
}

static void IRAM_ATTR wake_loop_isr(Component *component) { component->enable_loop_soon_any_context(); }

void attach_wake_interrupt(InternalGPIOPin *pin, Component *component, gpio::InterruptType type) {
  pin->attach_interrupt(&wake_loop_isr, component, type);
}

bool setup_wake_interrupt(GPIOPin *pin, Component *component, gpio::InterruptType type) {
  if (pin == nullptr)
    return false;
  pin->setup();
  if (!pin->is_internal())
    return false;
  attach_wake_interrupt(static_cast<InternalGPIOPin *>(pin), component, type);
  return true;
}

}  // namespace esphome
