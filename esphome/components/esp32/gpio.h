#pragma once

#ifdef USE_ESP32
#include "esphome/core/gpio_pin.h"
#include <esp_system.h>
#include <driver/gpio.h>

namespace esphome::esp32 {

// Static assertions to ensure our bit-packed fields can hold the enum values
static_assert(GPIO_NUM_MAX <= 256, "gpio_num_t has too many values for uint8_t");
static_assert(GPIO_DRIVE_CAP_MAX <= 4, "gpio_drive_cap_t has too many values for 2-bit field");

#ifdef CONFIG_FREERTOS_USE_TICKLESS_IDLE
struct ISRFuncArg {
  uint8_t pin;
  int8_t rtc_pin;
  uint8_t type;
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
  bool level;
  bool wake_level;
  ISRFuncArg *next;
#endif
  void (*func)(void *);
  void *arg;
};

void disable_gpio_wakeups();
#endif

class ESP32InternalGPIOPin final : public GPIOPin {
  // Its arg_ points at this pin, so the ISR-safe calls read the fields below directly.
  friend class esphome::ISRInternalGPIOPin;

 public:
  void set_pin(gpio_num_t pin) { this->pin_ = static_cast<uint8_t>(pin); }
  void set_inverted(bool inverted) { this->pin_flags_.inverted = inverted; }
  void set_drive_strength(gpio_drive_cap_t drive_strength) {
    this->pin_flags_.drive_strength = static_cast<uint8_t>(drive_strength);
  }
  void set_flags(gpio::Flags flags) { this->flags_ = flags; }

  void setup() override;
  void pin_mode(gpio::Flags flags) override;
  bool digital_read() override;
  void digital_write(bool value) override;
  size_t dump_summary(char *buffer, size_t len) const override;
  void detach_interrupt() const;
  template<typename T> void attach_interrupt(void (*func)(T *), T *arg, gpio::InterruptType type) const {
    this->attach_interrupt_(reinterpret_cast<void (*)(void *)>(func), arg, type);
  }
  ISRInternalGPIOPin to_isr() const;
  uint8_t get_pin() const { return this->pin_; }
  gpio::Flags get_flags() const override { return this->flags_; }
  bool is_inverted() const { return this->pin_flags_.inverted; }
  bool is_internal() override { return true; }
  gpio_num_t get_pin_num() const { return static_cast<gpio_num_t>(this->pin_); }
  gpio_drive_cap_t get_drive_strength() const { return static_cast<gpio_drive_cap_t>(this->pin_flags_.drive_strength); }
#ifdef USE_GPIO_HOLD
  /// Apply or release the pad hold. Does nothing unless the pin is configured with hold_state.
  void set_hold(bool hold) const;
  bool is_held() const override {
    if (!this->get_hold())
      return false;
    esp_reset_reason_t reason = esp_reset_reason();
    return reason == ESP_RST_DEEPSLEEP || reason == ESP_RST_SW;
  }
#endif

 protected:
  void attach_interrupt_(void (*func)(void *), void *arg, gpio::InterruptType type) const;
#ifdef CONFIG_FREERTOS_USE_TICKLESS_IDLE
  void enable_wakeup_(gpio_int_type_t type) const;
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
  void disable_wakeup_() const;
#endif
#endif

  // Memory layout: 8 bytes total on 32-bit systems (4 bytes vtable pointer + the 4 below)
  // more if sleep is enabled
  uint8_t pin_;          // GPIO pin number (0-255, actual max ~54 on ESP32)
  gpio::Flags flags_{};  // GPIO flags (1 byte)
  struct PinFlags {
    uint8_t inverted : 1;        // Invert pin logic (1 bit)
    uint8_t drive_strength : 2;  // Drive strength 0-3 (2 bits)
    uint8_t rtc_io : 5;          // RTC IO number + 1, 0 when not an RTC IO; set by to_isr()
  } pin_flags_{};                // Total: 1 byte
  gpio::Flags isr_flags_{};      // Mode last set by ISRInternalGPIOPin::pin_mode()
#ifdef CONFIG_FREERTOS_USE_TICKLESS_IDLE
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
  mutable bool wake_enabled_{false};
#endif
  mutable ISRFuncArg *isr_func_arg_{nullptr};  // Edge emulation state, reused on every attach
#endif
  // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
  static bool isr_service_installed;
};

}  // namespace esphome::esp32

#endif  // USE_ESP32
