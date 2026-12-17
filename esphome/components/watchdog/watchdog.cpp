#include "watchdog.h"

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cinttypes>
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

ESPHOME_LOG_TAG(TAG, "http_request.watchdog");

// Scopes can overlap, nested on one task or on different tasks, so the timeout stays at the longest
// active one and goes back to the configured value only when the last scope ends
static Mutex &scope_lock() {
  static Mutex lock;
  return lock;
}
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
static uint8_t active_scopes = 0;
static uint32_t active_timeout_ms = 0;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

WatchdogManager::WatchdogManager(uint32_t timeout_ms) {
  const uint32_t configured_ms = this->get_timeout_();
  // Nothing to raise when the watchdog is off
  if (timeout_ms == 0 || configured_ms == 0) {
    return;
  }
  this->timeout_ms_ = timeout_ms;
  LockGuard guard(scope_lock());
  if (active_scopes++ == 0) {
    active_timeout_ms = configured_ms;
  }
  if (timeout_ms > active_timeout_ms) {
    active_timeout_ms = timeout_ms;
    this->set_timeout_(timeout_ms);
  }
}

WatchdogManager::~WatchdogManager() {
  if (this->timeout_ms_ == 0) {
    return;
  }
  LockGuard guard(scope_lock());
  if (--active_scopes != 0) {
    return;
  }
  const uint32_t configured_ms = this->get_timeout_();
  if (active_timeout_ms != configured_ms) {
    this->set_timeout_(configured_ms);
  }
}

void WatchdogManager::set_timeout_(uint32_t timeout_ms) {
  ESP_LOGV(TAG, "Adjusting WDT to %" PRIu32 "ms", timeout_ms);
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

uint32_t WatchdogManager::get_timeout_() {
  uint32_t timeout_ms = 0;

#ifdef USE_ESP32_TASK_WDT
  timeout_ms = (uint32_t) CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
#endif  // USE_ESP32_TASK_WDT

#ifdef USE_RP2
  // The reload value set at boot; watchdog_get_count() is the time left on RP2350
  timeout_ms = USE_RP2_WATCHDOG_TIMEOUT;
#endif

  ESP_LOGVV(TAG, "get_timeout: %" PRIu32 "ms", timeout_ms);

  return timeout_ms;
}

}  // namespace esphome::watchdog
