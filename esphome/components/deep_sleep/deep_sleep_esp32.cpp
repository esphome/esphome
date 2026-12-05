#ifdef USE_ESP32
#include "soc/soc_caps.h"
#include "driver/gpio.h"
#include "deep_sleep_component.h"
#include "esphome/core/log.h"
#include <esp_idf_version.h>
#include "esphome/components/esp32/gpio.h"

namespace esphome::deep_sleep {

// Deep Sleep feature support matrix for ESP32 variants:
//
// | Variant   | ext0 | ext1 | Touch | GPIO wakeup |
// |-----------|------|------|-------|-------------|
// | ESP32     | ✓    | ✓    | ✓     |             |
// | ESP32-S2  | ✓    | ✓    | ✓     |             |
// | ESP32-S3  | ✓    | ✓    | ✓     |             |
// | ESP32-C2  |      |      |       | ✓           |
// | ESP32-C3  |      |      |       | ✓           |
// | ESP32-C5  |      | ✓    |       | ✓           |
// | ESP32-C6  |      | ✓    |       | ✓           |
// | ESP32-C61 |      | ✓    |       | ✓           |
// | ESP32-H2  |      | ✓    |       |             |
// | ESP32-P4  |      | ✓    | ✓     | ✓           |
//
// Each wakeup source below is gated on the SOC capability macro for it, so a
// new variant gets the sources its hardware has.
//
// Notes:
// - (✓) = Supported by hardware but not yet implemented in ESPHome
// - ext0: Single pin wakeup using RTC GPIO (esp_sleep_enable_ext0_wakeup)
// - ext1: Multiple pin wakeup (esp_sleep_enable_ext1_wakeup)
// - Touch: Touch pad wakeup (esp_sleep_enable_touchpad_wakeup)
// - GPIO wakeup: GPIO wakeup for RTC pins

ESPHOME_LOG_TAG(TAG, "deep_sleep");

esp_sleep_wakeup_cause_t primary_wakeup_cause() {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  // IDF 6 reports every source at once; pick one in the order the old single-cause call used.
  // UART is left out: it only wakes from light sleep.
  static constexpr uint8_t PRIORITY[] = {ESP_SLEEP_WAKEUP_TIMER, ESP_SLEEP_WAKEUP_GPIO, ESP_SLEEP_WAKEUP_EXT0,
                                         ESP_SLEEP_WAKEUP_EXT1, ESP_SLEEP_WAKEUP_TOUCHPAD};
  const uint32_t causes = esp_sleep_get_wakeup_causes() & ~BIT(ESP_SLEEP_WAKEUP_UNDEFINED);
  for (uint8_t cause : PRIORITY) {
    if (causes & BIT(cause))
      return static_cast<esp_sleep_wakeup_cause_t>(cause);
  }
  return causes == 0 ? ESP_SLEEP_WAKEUP_UNDEFINED : static_cast<esp_sleep_wakeup_cause_t>(__builtin_ctz(causes));
#else
  return esp_sleep_get_wakeup_cause();
#endif
}

WakeupCause get_wakeup_cause() {
  switch (primary_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_EXT0:
    case ESP_SLEEP_WAKEUP_EXT1:
    case ESP_SLEEP_WAKEUP_GPIO:
      return WAKEUP_CAUSE_GPIO;
    case ESP_SLEEP_WAKEUP_TIMER:
      return WAKEUP_CAUSE_TIMER;
    case ESP_SLEEP_WAKEUP_TOUCHPAD:
      return WAKEUP_CAUSE_TOUCH;
    case ESP_SLEEP_WAKEUP_UNDEFINED:
      return WAKEUP_CAUSE_NONE;
    default:
      return WAKEUP_CAUSE_UNKNOWN;
  }
}

optional<uint32_t> DeepSleepComponent::get_run_duration_() const {
  if (this->wakeup_cause_to_run_duration_.has_value()) {
    switch (get_wakeup_cause()) {
      case WAKEUP_CAUSE_GPIO:
        return this->wakeup_cause_to_run_duration_->gpio_cause;
      case WAKEUP_CAUSE_TOUCH:
        return this->wakeup_cause_to_run_duration_->touch_cause;
      default:
        return this->wakeup_cause_to_run_duration_->default_cause;
    }
  }
  return this->run_duration_;
}

void DeepSleepComponent::dump_config_platform_() {
  if (wakeup_pin_ != nullptr) {
    LOG_PIN("  Wakeup Pin: ", this->wakeup_pin_);
  }
  if (this->wakeup_cause_to_run_duration_.has_value()) {
    ESP_LOGCONFIG(TAG,
                  "  Default Wakeup Run Duration: %" PRIu32 " ms\n"
                  "  Touch Wakeup Run Duration: %" PRIu32 " ms\n"
                  "  GPIO Wakeup Run Duration: %" PRIu32 " ms",
                  this->wakeup_cause_to_run_duration_->default_cause, this->wakeup_cause_to_run_duration_->touch_cause,
                  this->wakeup_cause_to_run_duration_->gpio_cause);
  }
}

bool DeepSleepComponent::prepare_to_sleep_() {
  if (this->wakeup_pin_mode_ == WAKEUP_PIN_MODE_KEEP_AWAKE && this->wakeup_pin_ != nullptr &&
      this->wakeup_pin_->digital_read()) {
    // Defer deep sleep until inactive
    if (!this->next_enter_deep_sleep_) {
      this->status_set_warning();
      ESP_LOGW(TAG, "Waiting for wakeup pin state change");
    }
    this->defer_sleep_();
    return false;
  }
  return true;
}

void DeepSleepComponent::deep_sleep_() {
  // Timer wakeup - all variants support this
  if (this->sleep_duration_.has_value())
    esp_sleep_enable_timer_wakeup(*this->sleep_duration_);

#ifndef SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
#ifdef USE_GPIO_HOLD
  // Variants without per-pin deep sleep hold need the global enable
  gpio_deep_sleep_hold_en();
#else
  if (this->wakeup_pin_ != nullptr)
    gpio_deep_sleep_hold_en();
#endif
#endif

#ifdef CONFIG_FREERTOS_USE_TICKLESS_IDLE
  // disable other gpio wakesources
  esp32::disable_gpio_wakeups();
#endif

  // Single pin wakeup (ext0) - ESP32, S2, S3
#if SOC_PM_SUPPORT_EXT0_WAKEUP
  if (this->wakeup_pin_ != nullptr) {
    const auto gpio_pin = gpio_num_t(this->wakeup_pin_->get_pin());
    if (this->wakeup_pin_->get_flags() & gpio::FLAG_PULLUP) {
      gpio_sleep_set_pull_mode(gpio_pin, GPIO_PULLUP_ONLY);
    } else if (this->wakeup_pin_->get_flags() & gpio::FLAG_PULLDOWN) {
      gpio_sleep_set_pull_mode(gpio_pin, GPIO_PULLDOWN_ONLY);
    }
    gpio_sleep_set_direction(gpio_pin, GPIO_MODE_INPUT);
    gpio_hold_en(gpio_pin);
    bool level = !this->wakeup_pin_->is_inverted();
    if (this->wakeup_pin_mode_ == WAKEUP_PIN_MODE_INVERT_WAKEUP && this->wakeup_pin_->digital_read()) {
      level = !level;
    }
    esp_sleep_enable_ext0_wakeup(gpio_pin, level);
  }

  // GPIO wakeup - C2, C3, C5, C6, C61, P4 (no variant has both ext0 and this)
#elif SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
  if (this->wakeup_pin_ != nullptr) {
    const auto gpio_pin = gpio_num_t(this->wakeup_pin_->get_pin());
    // Make sure GPIO is in input mode, not all RTC GPIO pins are input by default
    gpio_set_direction(gpio_pin, GPIO_MODE_INPUT);
    bool level = !this->wakeup_pin_->is_inverted();
    if (this->wakeup_pin_mode_ == WAKEUP_PIN_MODE_INVERT_WAKEUP && this->wakeup_pin_->digital_read()) {
      level = !level;
    }
    // Internal pullup/pulldown resistors are enabled automatically, when
    // ESP_SLEEP_GPIO_ENABLE_INTERNAL_RESISTORS is set (by default it is)
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(1ULL << this->wakeup_pin_->get_pin(),
                                                        static_cast<esp_sleep_gpio_wake_up_mode_t>(level));
#else
    esp_deep_sleep_enable_gpio_wakeup(1ULL << this->wakeup_pin_->get_pin(),
                                      static_cast<esp_deepsleep_gpio_wake_up_mode_t>(level));
#endif
  }
#endif

  // Multiple pin wakeup (ext1) - All except C2, C3
#if SOC_PM_SUPPORT_EXT1_WAKEUP
  if (this->ext1_wakeup_.has_value()) {
    esp_sleep_enable_ext1_wakeup(this->ext1_wakeup_->mask, this->ext1_wakeup_->wakeup_mode);
  }
#endif

  // Touch wakeup - ESP32, S2, S3, P4
#if SOC_PM_SUPPORT_TOUCH_SENSOR_WAKEUP
  if (this->touch_wakeup_.has_value() && *(this->touch_wakeup_)) {
    esp_sleep_enable_touchpad_wakeup();
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
  }
#endif

  esp_deep_sleep_start();
}

bool DeepSleepComponent::should_teardown_() { return true; }

}  // namespace esphome::deep_sleep

#endif  // USE_ESP32
