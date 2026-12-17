#include "watchdog.h"

#include "esphome/core/application.h"

#include <algorithm>
#include <cstdint>
#ifdef USE_ESP32
#include "esp_idf_version.h"
#include "esp_task_wdt.h"
#endif
#ifdef USE_RP2
#include "hardware/watchdog.h"
#include "pico/stdlib.h"
#endif

namespace esphome::watchdog {

// Elsewhere a scope can change nothing
#if defined(USE_ESP32_TASK_WDT) || defined(USE_RP2)

namespace {

#ifdef USE_ESP32_TASK_WDT
constexpr uint32_t CONFIGURED_TIMEOUT_MS = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
#else
constexpr uint32_t CONFIGURED_TIMEOUT_MS = USE_RP2_WATCHDOG_TIMEOUT;
#endif

// Only the main loop task is watched, so only scopes on it change the watchdog, and they nest in order
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
uint32_t applied_timeout_ms = CONFIGURED_TIMEOUT_MS;

/// Applies the timeout and restarts the countdown.
void set_timeout(uint32_t timeout_ms) {
#ifdef USE_ESP32_TASK_WDT
  esp_task_wdt_config_t wdt_config = {
      .timeout_ms = timeout_ms,
      .idle_core_mask = 0,
      .trigger_panic = false,
  };
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU0
  wdt_config.idle_core_mask |= (1U << 0U);
#endif
#if CONFIG_ESP_TASK_WDT_CHECK_IDLE_TASK_CPU1
  wdt_config.idle_core_mask |= (1U << 1U);
#endif
#if CONFIG_ESP_TASK_WDT_PANIC
  wdt_config.trigger_panic = true;
#endif
  esp_task_wdt_reconfigure(&wdt_config);
#endif  // USE_ESP32_TASK_WDT

#ifdef USE_RP2
  watchdog_enable(timeout_ms, true);
#endif
}

}  // namespace

WatchdogManager::WatchdogManager(uint32_t timeout_ms) {
  // Nothing to raise when the watchdog is off
  if (timeout_ms == 0 || CONFIGURED_TIMEOUT_MS == 0) {
    return;
  }
#ifdef USE_ESP32_TASK_WDT
  // A scope on a task the watchdog does not watch protects nothing
  if (esp_task_wdt_status(nullptr) != ESP_OK) {
    return;
  }
#endif
  this->timeout_ms_ = timeout_ms;
  this->saved_timeout_ms_ = applied_timeout_ms;
  applied_timeout_ms = std::max(timeout_ms, applied_timeout_ms);
  // Restarts the countdown even when an outer scope already set as long a timeout
  set_timeout(applied_timeout_ms);
}

WatchdogManager::~WatchdogManager() {
  if (this->timeout_ms_ == 0) {
    return;
  }
  if (applied_timeout_ms != this->saved_timeout_ms_) {
    applied_timeout_ms = this->saved_timeout_ms_;
    set_timeout(applied_timeout_ms);
  }
}

#else

WatchdogManager::WatchdogManager(uint32_t /*timeout_ms*/) {}
WatchdogManager::~WatchdogManager() = default;

#endif

}  // namespace esphome::watchdog
