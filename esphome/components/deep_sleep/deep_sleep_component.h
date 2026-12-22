#pragma once

#include "esphome/core/base_automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#ifdef USE_ESP32
#include <esp_sleep.h>
#include "soc/soc_caps.h"
#endif

#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/time.h"
#endif

#include <cinttypes>

namespace esphome::deep_sleep {

#if defined(USE_ESP32) || defined(USE_BK72XX)

/** The values of this enum define what should be done if deep sleep is set up with a wakeup pin on the ESP32
 * and the scenario occurs that the wakeup pin is already in the wakeup state.
 */
enum WakeupPinMode {
  WAKEUP_PIN_MODE_IGNORE = 0,  ///< Ignore the fact that we will wake up when going into deep sleep.
  WAKEUP_PIN_MODE_KEEP_AWAKE,  ///< As long as the wakeup pin is still in the wakeup state, keep awake.

  /** Automatically invert the wakeup level. For example if we were set up to wake up on HIGH, but the pin
   * is already high when attempting to enter deep sleep, re-configure deep sleep to wake up on LOW level.
   */
  WAKEUP_PIN_MODE_INVERT_WAKEUP,
};
#endif

#if defined(USE_BK72XX) || (defined(USE_ESP32) && SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP)
struct WakeUpPinItem {
  InternalGPIOPin *wakeup_pin;
  WakeupPinMode wakeup_pin_mode;
#ifdef USE_BK72XX
  bool wakeup_level;
#endif
};
#endif  // USE_BK72XX || (USE_ESP32 && SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP)

#ifdef USE_ESP32
#if SOC_PM_SUPPORT_EXT1_WAKEUP
struct Ext1Wakeup {
  uint64_t mask;
  esp_sleep_ext1_wakeup_mode_t wakeup_mode;
};
#endif

struct WakeupCauseToRunDuration {
  // Run duration if woken up by timer or any other reason besides those below.
  uint32_t default_cause;
  // Run duration if woken up by touch pads.
  uint32_t touch_cause;
  // Run duration if woken up by GPIO pins.
  uint32_t gpio_cause;
};

#endif  // USE_ESP32

/// Why the device woke from deep sleep. Passed to on_wake automations.
enum WakeupCause : uint8_t {
  /// The device did not wake from deep sleep (for example a cold boot, reset or OTA restart).
  WAKEUP_CAUSE_NONE = 0,
  /// The device woke from deep sleep, but the source could not be identified.
  WAKEUP_CAUSE_UNKNOWN,
  /// The device was woken by the sleep timer.
  WAKEUP_CAUSE_TIMER,
  /// The device was woken by a GPIO pin (wakeup_pin or esp32_ext1_wakeup).
  WAKEUP_CAUSE_GPIO,
  /// The device was woken by a touch pad.
  WAKEUP_CAUSE_TOUCH,
};

/// Return why the device woke from deep sleep. Implemented per platform.
WakeupCause get_wakeup_cause();

#ifdef USE_ESP32
/// The single wakeup source of this boot, in the priority order of IDF 5's esp_sleep_get_wakeup_cause().
esp_sleep_wakeup_cause_t primary_wakeup_cause();
#endif

/// Return true when this boot is a wake from deep sleep.
inline bool woke_from_deep_sleep() { return get_wakeup_cause() != WAKEUP_CAUSE_NONE; }

#ifdef USE_DEEP_SLEEP_ON_WAKE

/// Calls Fn once on boot when the device woke from deep sleep, with the wakeup cause.
template<auto Fn, uint32_t PRIORITY_BITS> class WakeCallback final : public PriorityComponent<PRIORITY_BITS> {
 public:
  void setup() override {
    const WakeupCause cause = get_wakeup_cause();
    if (cause != WAKEUP_CAUSE_NONE) {
      Fn(cause);
    }
  }
};

#if defined(USE_ESP32) && SOC_PM_SUPPORT_EXT1_WAKEUP
/// Calls Fn once on boot when the device was woken from deep sleep by ext1 pin PIN.
template<auto Fn, uint32_t PRIORITY_BITS, uint8_t PIN>
class Ext1WakeCallback final : public PriorityComponent<PRIORITY_BITS> {
 public:
  void setup() override {
    if (primary_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1 && (esp_sleep_get_ext1_wakeup_status() & (1ULL << PIN))) {
      Fn();
    }
  }
};
#endif

#if defined(USE_ESP32) && SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
/// Calls Fn once on boot when the device was woken from deep sleep by GPIO wakeup pin PIN.
template<auto Fn, uint32_t PRIORITY_BITS, uint8_t PIN>
class GpioWakeCallback final : public PriorityComponent<PRIORITY_BITS> {
 public:
  void setup() override {
    if (primary_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO && (esp_sleep_get_gpio_wakeup_status() & (1ULL << PIN))) {
      Fn();
    }
  }
};
#endif

#endif  // USE_DEEP_SLEEP_ON_WAKE

/** This component allows setting up the node to go into deep sleep mode to conserve battery.
 *
 * To set this component up, first set *when* the deep sleep should trigger using set_run_cycles
 * and set_run_duration, then set how long the deep sleep should last using set_sleep_duration and optionally
 * on the ESP32 set_wakeup_pin.
 */
class DeepSleepComponent final : public Component {
 public:
  /// Set the duration in ms the component should sleep once it's in deep sleep mode.
  void set_sleep_duration(uint32_t time_ms) { this->sleep_duration_ = uint64_t(time_ms) * 1000; }
#ifdef USE_TIME
  /// Set the sleep duration to end at the next hour:minute:second local time on the clock.
  void set_sleep_until(time::RealTimeClock *clock, uint8_t hour, uint8_t minute, uint8_t second);
#endif
#if defined(USE_ESP32) && SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
  SLOT_LIST_REQUIRES(DEEP_SLEEP_WAKEUP_PIN_COUNT)
  void add_wakeup_pin(InternalGPIOPin *wakeup_pin, WakeupPinMode wakeup_pin_mode = WAKEUP_PIN_MODE_IGNORE) {
    this->wakeup_pins_.push_back(WakeUpPinItem{wakeup_pin, wakeup_pin_mode});
  }
#elif defined(USE_ESP32)
  /** Set the pin to wake up to on the ESP32 once it's in deep sleep mode.
   * Use the inverted property to set the wakeup level.
   */
  void set_wakeup_pin(InternalGPIOPin *pin) { this->wakeup_pin_ = pin; }

  void set_wakeup_pin_mode(WakeupPinMode wakeup_pin_mode) { this->wakeup_pin_mode_ = wakeup_pin_mode; }
#endif  // USE_ESP32

#if defined(USE_BK72XX)
  SLOT_LIST_REQUIRES(DEEP_SLEEP_WAKEUP_PIN_COUNT)
  void add_wakeup_pin(InternalGPIOPin *wakeup_pin, WakeupPinMode wakeup_pin_mode) {
    this->wakeup_pins_.push_back(WakeUpPinItem{wakeup_pin, wakeup_pin_mode, !wakeup_pin->is_inverted()});
  }
#endif  // USE_BK72XX

#if defined(USE_ESP32)
#if SOC_PM_SUPPORT_EXT1_WAKEUP
  void set_ext1_wakeup(Ext1Wakeup ext1_wakeup) { this->ext1_wakeup_ = ext1_wakeup; }
#endif

#if SOC_PM_SUPPORT_TOUCH_SENSOR_WAKEUP
  void set_touch_wakeup(bool touch_wakeup) { this->touch_wakeup_ = touch_wakeup; }
#endif

  // Set the duration in ms for how long the code should run before entering
  // deep sleep mode, according to the cause the ESP32 has woken.
  void set_run_duration(WakeupCauseToRunDuration wakeup_cause_to_run_duration) {
    this->wakeup_cause_to_run_duration_ = wakeup_cause_to_run_duration;
  }
#endif  // USE_ESP32

  /// Set a duration in ms for how long the code should run before entering deep sleep mode.
  void set_run_duration(uint32_t time_ms) { this->run_duration_ = time_ms; }

  void setup() override;
  void dump_config() override;
  void loop() override;
  float get_setup_priority() const override;

  /// Helper to enter deep sleep mode
  void begin_sleep(bool manual = false);

  void prevent_deep_sleep() { this->prevent_ = true; }
  void allow_deep_sleep() { this->prevent_ = false; }

 protected:
  // Returns nullopt if no run duration is set. Otherwise, returns the run
  // duration before entering deep sleep.
  optional<uint32_t> get_run_duration_() const;

  void dump_config_platform_();
  bool prepare_to_sleep_();
  void deep_sleep_();
  void schedule_sleep_();
  bool should_teardown_();

  void defer_sleep_() {
    this->next_enter_deep_sleep_ = true;
    this->enable_loop();
  }

#ifdef USE_BK72XX
  void setup_wakeup_pins_();
  bool pin_prevents_sleep_(WakeUpPinItem &pin_item) const;
  bool get_real_pin_state_(InternalGPIOPin &pin) const { return (pin.digital_read() ^ pin.is_inverted()); }
#endif  // USE_BK72XX

  optional<uint64_t> sleep_duration_;

#ifdef USE_ESP32
#if !SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
  InternalGPIOPin *wakeup_pin_{nullptr};
  WakeupPinMode wakeup_pin_mode_{WAKEUP_PIN_MODE_IGNORE};
#endif

#if SOC_PM_SUPPORT_EXT1_WAKEUP
  optional<Ext1Wakeup> ext1_wakeup_;
#endif

  optional<bool> touch_wakeup_;

  optional<WakeupCauseToRunDuration> wakeup_cause_to_run_duration_;
#endif  // USE_ESP32

  optional<uint32_t> run_duration_;
  bool next_enter_deep_sleep_{false};
  bool prevent_{false};
#if defined(USE_BK72XX) || (defined(USE_ESP32) && SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP)
  // Last, so the inline storage does not push the other members past short load offsets
  [[no_unique_address]] SlotList<WakeUpPinItem, DEEP_SLEEP_WAKEUP_PIN_COUNT> wakeup_pins_;
#endif
};

extern bool global_has_deep_sleep;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::deep_sleep
