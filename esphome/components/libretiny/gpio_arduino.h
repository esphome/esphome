#pragma once

#ifdef USE_LIBRETINY
#include "esphome/core/gpio_pin.h"

namespace esphome::libretiny {

class ArduinoInternalGPIOPin final : public GPIOPin {
  friend class ::esphome::ISRInternalGPIOPin;

 public:
  void set_pin(uint8_t pin) { pin_ = pin; }
  void set_inverted(bool inverted) { inverted_ = inverted; }
  void set_flags(gpio::Flags flags) { flags_ = flags; }

  void setup() override { pin_mode(flags_); }
  bool setup_open_drain(bool pullup);
  void pin_mode(gpio::Flags flags) override;
  bool digital_read() override;
  void digital_write(bool value) override;
  size_t dump_summary(char *buffer, size_t len) const override;
  void detach_interrupt() const;
  template<typename T> void attach_interrupt(void (*func)(T *), T *arg, gpio::InterruptType type) const {
    this->attach_interrupt_(reinterpret_cast<void (*)(void *)>(func), arg, type);
  }
  ISRInternalGPIOPin to_isr() const;
  uint8_t get_pin() const { return pin_; }
  gpio::Flags get_flags() const override { return flags_; }
  bool is_inverted() const { return inverted_; }
  bool is_internal() override { return true; }

 protected:
  void attach_interrupt_(void (*func)(void *), void *arg, gpio::InterruptType type) const;

  uint8_t pin_;
  bool inverted_ : 1 {};
  // LibreTiny drops writes to a pin that is not an output; keep the level until it becomes one.
  // Remove with bk_enter_output() and rtl_preset_level() once LibreTiny handles this.
  // These bits share a byte with the ISR copy, so a pin must not be written from an ISR and the loop at once.
  bool output_ : 1 {};
  bool level_ : 1 {};
  gpio::Flags flags_{};
#ifdef USE_BK72XX
  void *open_drain_info_{nullptr};
#endif
#if !defined(CLANG_TIDY) && (defined(USE_RTL87XX) || defined(USE_LN882X))
  void *open_drain_data_{nullptr};
#endif
};

}  // namespace esphome::libretiny

#endif  // USE_LIBRETINY
