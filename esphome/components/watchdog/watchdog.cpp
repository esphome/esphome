#include "watchdog.h"

#include <algorithm>
#ifdef USE_ESP32
#include <sdkconfig.h>
#include "esp_idf_version.h"
#include "esp_task_wdt.h"
#endif
#ifdef USE_RP2
#include "hardware/watchdog.h"
#include "pico/stdlib.h"
#endif
#ifdef USE_LIBRETINY
#include "esphome/core/hal.h"
#include <lt_api.h>
#endif

namespace esphome::watchdog {

// Elsewhere a scope can change nothing
#if defined(USE_ESP32_TASK_WDT) || defined(USE_RP2) || defined(USE_LIBRETINY)

namespace {

#ifdef USE_ESP32_TASK_WDT
constexpr uint32_t CONFIGURED_TIMEOUT_MS = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
#elif defined(USE_RP2)
constexpr uint32_t CONFIGURED_TIMEOUT_MS = USE_RP2_WATCHDOG_TIMEOUT;
#else
constexpr uint32_t CONFIGURED_TIMEOUT_MS = libretiny::WDT_TIMEOUT_MS;  // what arch_init() enables
#endif

// Only scopes on the main loop change the watchdog (on ESP32 the only task it watches; on RP2 and
// LibreTiny the only task that opens scopes), so they nest in order
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
uint32_t applied_timeout_ms = CONFIGURED_TIMEOUT_MS;
#ifdef USE_LN882X
// Open scopes; only the last one to close restores the boot period
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
uint8_t open_scopes = 0;
#endif

/// Applies the timeout and restarts the countdown; `boot` restores the period arch_init() set.
void set_timeout(uint32_t timeout_ms, [[maybe_unused]] bool boot) {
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

#ifdef USE_LIBRETINY
#if defined(USE_BK72XX) || defined(USE_LN882X)
  timeout_ms = std::min(timeout_ms, libretiny::WDT_MAX_MS);
#endif
#ifdef USE_LN882X
  // lt_wdt_enable() rounds down to a power-of-two period; twice the request rounds it up instead
  if (!boot) {
    timeout_ms *= 2;
  }
#endif
  lt_wdt_enable(timeout_ms);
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
  this->saved_timeout_ms_ = applied_timeout_ms;
  applied_timeout_ms = std::max(timeout_ms, applied_timeout_ms);
#ifdef USE_LN882X
  open_scopes++;
#endif
  // Restarts the countdown even when an outer scope already set as long a timeout
  set_timeout(applied_timeout_ms, false);
}

WatchdogManager::~WatchdogManager() {
  // Zero when the scope changed nothing
  if (this->saved_timeout_ms_ == 0) {
    return;
  }
#ifdef USE_LN882X
  // Every scope doubled the period it applied, even one that kept the boot timeout
  const bool boot = --open_scopes == 0;
#else
  const bool boot = false;
#endif
  if (boot || applied_timeout_ms != this->saved_timeout_ms_) {
    applied_timeout_ms = this->saved_timeout_ms_;
    set_timeout(applied_timeout_ms, boot);
  }
}

#else

WatchdogManager::WatchdogManager(uint32_t /*timeout_ms*/) {}
WatchdogManager::~WatchdogManager() = default;

#endif

}  // namespace esphome::watchdog
