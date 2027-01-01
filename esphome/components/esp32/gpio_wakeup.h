#pragma once

// Private to the esp32 GPIO code: light sleep wakeup for GPIO interrupts (enable_gpio_wakeup).
#ifdef USE_ESP32
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_err.h>
#include <sdkconfig.h>
#include <soc/soc_caps.h>
#include <cstdint>

#if SOC_RTCIO_PIN_COUNT > 0
#include <hal/rtc_io_hal.h>
#endif

// Some variants don't map RTC IO numbers 1:1 to GPIO numbers
#if defined(USE_ESP32_VARIANT_ESP32) || defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32H21)
#define RTCIO_NEED_MAPPING 1  // NOLINT
#endif

#if defined(USE_GPIO_LIGHTSLEEP_WAKEUP) && defined(CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP)
// Peripheral power-down turns the GPIO wakeup off, so wake-capable pins use ext1 instead.
#define GPIO_WAKE_EXT1 1  // NOLINT
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
// ext1 hands the pad to LP IO, which must be handed back for digital use.
#define GPIO_WAKE_LP_IO 1  // NOLINT
#endif
#endif

namespace esphome::esp32 {

/// RTC IO number of a GPIO, or -1 when it is not an RTC IO.
static inline int rtc_io_index(gpio_num_t pin) {
#if SOC_RTCIO_PIN_COUNT > 0
  if (rtc_gpio_is_valid_gpio(pin)) {
#ifdef RTCIO_NEED_MAPPING
    return rtc_io_number_get(pin);
#else
    return pin;
#endif
  }
#endif
  return -1;
}

#ifdef USE_GPIO_LIGHTSLEEP_WAKEUP
class ESP32InternalGPIOPin;

/// Edge emulation state of one pin, allocated on its first edge attach and reused afterwards.
struct ISRFuncArg {
  uint8_t pin;
  int8_t rtc_io;
  uint8_t type;  // gpio_int_type_t
  bool level;    // level the ISR last handled
  void (*func)(void *);
  void *arg;
};

/// Pins with an armed wakeup, by GPIO number.
extern uint64_t gpio_wake_armed;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Attach an interrupt that also wakes the chip from light sleep.
/// Returns false, after a warning, when the pin cannot wake the chip and needs a plain interrupt.
bool gpio_wakeup_attach(gpio_num_t pin, gpio_int_type_t type, void (*func)(void *), void *arg, ISRFuncArg *&state);
/// Remove the handler and disarm the wakeup of a pin.
void gpio_wakeup_detach(const ESP32InternalGPIOPin &pin);
/// Clear every light sleep wake source a pin armed; called before deep sleep.
void disable_gpio_wakeups();
#endif

#ifdef GPIO_WAKE_EXT1
/// Register the light sleep enter callback that re-arms ext1; called once before light sleep is enabled.
esp_err_t register_gpio_wakeup_sleep_callback();
/// Hand an ext1 pad back to the digital GPIO and release its hold. Task context.
void gpio_wakeup_release_pad(gpio_num_t pin);

static inline bool IRAM_ATTR gpio_wake_pad_armed(gpio_num_t pin) {
  // ext1 pins are all below GPIO32; the compare folds away on variants with 32 GPIOs or fewer
  return (SOC_GPIO_PIN_COUNT <= 32 || pin < 32) && ((static_cast<uint32_t>(gpio_wake_armed) >> (pin & 31)) & 1);
}

/// ISR-safe gpio_wakeup_release_pad(), using inline HAL calls only.
static inline void IRAM_ATTR isr_gpio_wakeup_release_pad(gpio_num_t pin, uint8_t rtc_io) {
  if (!gpio_wake_pad_armed(pin))
    return;
  rtcio_hal_hold_disable(rtc_io - 1);
#ifdef GPIO_WAKE_LP_IO
  rtcio_hal_function_select(rtc_io - 1, RTCIO_LL_FUNC_DIGITAL);
  rtcio_ll_output_mode_set(rtc_io - 1, RTCIO_LL_OUTPUT_NORMAL);
  rtcio_hal_output_disable(rtc_io - 1);
  rtcio_hal_input_disable(rtc_io - 1);
  // ext1 enabled the LP IO clock without counting it; it cannot be turned off from an ISR.
#endif
}
#endif

}  // namespace esphome::esp32

#endif  // USE_ESP32
