#pragma once
#include <algorithm>
#include <concepts>
#include <cstdint>
#include <type_traits>

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {

/// Maximum buffer size for dump_summary output
inline constexpr size_t GPIO_SUMMARY_MAX_LEN = 48;

#ifdef USE_ESP8266
#define LOG_PIN(prefix, pin) log_pin(TAG, F(prefix), pin)
#else
#define LOG_PIN(prefix, pin) log_pin(TAG, prefix, pin)
#endif

// put GPIO flags in a namespace to not pollute esphome namespace
namespace gpio {

enum Flags : uint8_t {
  // Can't name these just INPUT because of Arduino defines :(
  FLAG_NONE = 0x00,
  FLAG_INPUT = 0x01,
  FLAG_OUTPUT = 0x02,
  FLAG_OPEN_DRAIN = 0x04,
  FLAG_PULLUP = 0x08,
  FLAG_PULLDOWN = 0x10,
  FLAG_HOLD = 0x20,
};

class FlagsHelper {
 public:
  constexpr FlagsHelper(Flags val) : val_(val) {}
  constexpr operator Flags() const { return val_; }

 protected:
  Flags val_;
};
constexpr FlagsHelper operator&(Flags lhs, Flags rhs) {
  return static_cast<Flags>(static_cast<uint8_t>(lhs) & static_cast<uint8_t>(rhs));
}
constexpr FlagsHelper operator|(Flags lhs, Flags rhs) {
  return static_cast<Flags>(static_cast<uint8_t>(lhs) | static_cast<uint8_t>(rhs));
}

enum InterruptType : uint8_t {
  INTERRUPT_RISING_EDGE = 1,
  INTERRUPT_FALLING_EDGE = 2,
  INTERRUPT_ANY_EDGE = 3,
  INTERRUPT_LOW_LEVEL = 4,
  INTERRUPT_HIGH_LEVEL = 5,
};

}  // namespace gpio

class GPIOPin {
 public:
  virtual void setup() = 0;

  virtual void pin_mode(gpio::Flags flags) = 0;

  /**
   * @brief Retrieve GPIO pin flags.
   *
   * @return The GPIO flags describing the pin mode and properties.
   */
  virtual gpio::Flags get_flags() const = 0;

  virtual bool digital_read() = 0;

  virtual void digital_write(bool value) = 0;

  /// Write a summary of this pin to the provided buffer.
  /// @param buffer The buffer to write to
  /// @param len The size of the buffer (must be > 0)
  /// @return The number of characters that would be written (excluding null terminator),
  ///         which may exceed len-1 if truncation occurred (snprintf semantics)
  virtual size_t dump_summary(char *buffer, size_t len) const;

  /// Only the platform pin class behind the InternalGPIOPin alias may return true:
  /// callers static_cast to InternalGPIOPin on it.
  virtual bool is_internal() { return false; }
#ifdef USE_GPIO_HOLD
  bool get_hold() const { return this->get_flags() & gpio::FLAG_HOLD; }
  virtual bool is_held() const { return false; }
#else
  bool get_hold() const { return false; }
  bool is_held() const { return false; }
#endif
};

// The one platform pin class, which alone builds an ISRInternalGPIOPin from itself in to_isr()
#if defined(USE_ESP32)
namespace esp32 {
class ESP32InternalGPIOPin;
}
#elif defined(USE_ESP8266)
namespace esp8266 {
class ESP8266GPIOPin;
}
#elif defined(USE_LIBRETINY)
namespace libretiny {
class ArduinoInternalGPIOPin;
}
#elif defined(USE_RP2)
namespace rp2 {
class RP2GPIOPin;
}
#elif defined(USE_HOST)
namespace host {
class HostGPIOPin;
}
#elif defined(USE_ZEPHYR)
namespace zephyr {
class ZephyrGPIOPin;
}
#endif

/// ISR-safe handle to an internal pin (no virtual calls); every handle points at the pin itself and shares its state.
/// Get one from pin->to_isr().
class ISRInternalGPIOPin {
#if defined(USE_ESP32)
  friend class esp32::ESP32InternalGPIOPin;
#elif defined(USE_ESP8266)
  friend class esp8266::ESP8266GPIOPin;
#elif defined(USE_LIBRETINY)
  friend class libretiny::ArduinoInternalGPIOPin;
#elif defined(USE_RP2)
  friend class rp2::RP2GPIOPin;
#elif defined(USE_HOST)
  friend class host::HostGPIOPin;
#elif defined(USE_ZEPHYR)
  friend class zephyr::ZephyrGPIOPin;
#endif

 public:
  ISRInternalGPIOPin() = default;
  ISRInternalGPIOPin(void *arg) : arg_(arg) {}
  bool digital_read();
  void digital_write(bool value);
  void clear_interrupt();
  void pin_mode(gpio::Flags flags);

  /// Physical bus operations: low drives the pin, release leaves it high impedance.
  /// Call only after InternalGPIOPin::setup_open_drain(). Check the backend's timing before use in strict bus slots.
  void open_drain_pull_low();
  void open_drain_release();
  bool open_drain_read();

 protected:
  // Only to_isr() builds a handle from a pin, since it also prepares the pin (the RTC IO number on ESP32).
  template<std::derived_from<GPIOPin> T>
  explicit ISRInternalGPIOPin(const T *pin)
      : arg_(const_cast<T *>(pin)) {}  // NOLINT(cppcoreguidelines-pro-type-const-cast)

  void *arg_{nullptr};
};

// What callers of the InternalGPIOPin alias (bound in esphome/core/gpio.h) rely on beyond
// GPIOPin. setup_open_drain(pullup) replaces setup() for an exclusive bus pin: it must start released,
// enable physical input reads and return false when the requested configuration cannot be provided.
// A failed attempt must not drive the pin, so the caller can retry without the optional pull-up.
// Inverted pins are rejected before changing the hardware; these operations always use physical levels.
// Do not reconfigure the pin with setup() or pin_mode() after open-drain setup;
// get_flags() is backend-specific and does not track the current bus level.
// The class must be final so calls to the GPIOPin virtuals through the alias are direct.
// int is arbitrary: any T * exercises the public attach_interrupt<T> template.
template<typename T>
concept InternalGPIOPinContract =
    std::derived_from<T, GPIOPin> && std::is_final_v<T> &&
    requires(const T pin, T &mutable_pin, void (*func)(int *), int *arg, gpio::InterruptType type) {
      { pin.get_pin() } -> std::same_as<uint8_t>;
      { pin.is_inverted() } -> std::same_as<bool>;
      { pin.to_isr() } -> std::same_as<ISRInternalGPIOPin>;
      { mutable_pin.setup_open_drain(true) } -> std::same_as<bool>;
      { pin.detach_interrupt() } -> std::same_as<void>;
      { pin.attach_interrupt(func, arg, type) } -> std::same_as<void>;
    };

// Inline default implementation for GPIOPin::dump_summary.
// Writes an empty summary; subclasses override to provide pin details.
inline size_t GPIOPin::dump_summary(char *buffer, size_t len) const {
  if (len > 0)
    buffer[0] = '\0';
  return 0;
}

// Inline helper for log_pin - allows compiler to inline into log_pin in gpio.cpp
inline void log_pin_with_prefix(const char *tag, const char *prefix, GPIOPin *pin) {
  char buffer[GPIO_SUMMARY_MAX_LEN];
  size_t len = pin->dump_summary(buffer, sizeof(buffer));
  len = std::min(len, sizeof(buffer) - 1);
  esp_log_printf_(ESPHOME_LOG_LEVEL_CONFIG, tag, __LINE__, ESPHOME_LOG_FORMAT("%s%.*s"), prefix, (int) len, buffer);
}

// log_pin function declarations - implementation in gpio.cpp
#ifdef USE_ESP8266
void log_pin(const char *tag, const __FlashStringHelper *prefix, GPIOPin *pin);
#else
void log_pin(const char *tag, const char *prefix, GPIOPin *pin);
#endif

/// Drive \p pin to \p level for \p width_us microseconds, then to the opposite level. A width of 0 writes the
/// two levels back to back. Blocks for the pulse; pin must not be null.
void pulse_pin(GPIOPin *pin, bool level, uint32_t width_us = 0);

/// Waveform for pulse_reset(): high, low, then high again. Name the fields at the call site, e.g.
/// pulse_reset(this->reset_pin_, {.high_before_ms = 1, .low_ms = 10}).
struct ResetPulse {
  uint32_t high_before_ms{0};  ///< Drive high this long first; skipped when 0
  uint32_t low_ms{0};          ///< Hold the pin low (in reset) this long
  uint32_t high_after_ms{0};   ///< Wait this long after releasing the pin
};

namespace internal {
/// Out-of-line body of pulse_reset(); call that instead.
void pulse_reset_ms(GPIOPin *pin, uint32_t high_before_ms, uint32_t low_ms, uint32_t high_after_ms);
}  // namespace internal

/// Set up an active-low reset pin and drive it through \p pulse. Blocks for the whole sequence;
/// does nothing when pin is null. Inline so the fields reach pulse_reset_ms() in registers
/// (RISC-V would otherwise pass the struct by reference).
ESPHOME_ALWAYS_INLINE inline void pulse_reset(GPIOPin *pin, ResetPulse pulse) {
  internal::pulse_reset_ms(pin, pulse.high_before_ms, pulse.low_ms, pulse.high_after_ms);
}

/// Set up \p pin and drive it to \p level. Does nothing when pin is null, so an optional pin needs no check.
void setup_output_pin(GPIOPin *pin, bool level);

}  // namespace esphome
