#include "watchdog.h"

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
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

namespace {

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

/// The timeout the firmware is configured with; 0 when the watchdog is off.
uint32_t configured_timeout_ms() {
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

// Scopes can overlap, nested on one task or on different tasks, so the watchdog follows the longest live
// scope and goes back to the configured timeout when none is left. Nothing logs under the lock: a log line
// sent over MQTT publishes through another scope. Built at boot, so a scope never allocates.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
Mutex scope_lock;
WatchdogManager *live_scopes = nullptr;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace

uint32_t WatchdogManager::longest_live_ms(uint32_t configured_ms) {
  uint32_t longest_ms = configured_ms;
  for (const WatchdogManager *scope = live_scopes; scope != nullptr; scope = scope->next_) {
    longest_ms = std::max(longest_ms, scope->timeout_ms_);
  }
  return longest_ms;
}

WatchdogManager::WatchdogManager(uint32_t timeout_ms) {
  const uint32_t configured_ms = configured_timeout_ms();
  // Nothing to raise when the watchdog is off
  if (timeout_ms == 0 || configured_ms == 0) {
    return;
  }
  this->timeout_ms_ = timeout_ms;
  bool raised;
  {
    LockGuard guard(scope_lock);
    const uint32_t before_ms = longest_live_ms(configured_ms);
    this->next_ = live_scopes;
    live_scopes = this;
    raised = timeout_ms > before_ms;
    // Even when an outer scope already set as long a timeout, this one gets its full time
    set_timeout(raised ? timeout_ms : before_ms);
  }
  if (raised) {
    ESP_LOGV(TAG, "Adjusting WDT to %" PRIu32 "ms", timeout_ms);
  }
}

WatchdogManager::~WatchdogManager() {
  if (this->timeout_ms_ == 0) {
    return;
  }
  const uint32_t configured_ms = configured_timeout_ms();
  LockGuard guard(scope_lock);
  for (WatchdogManager **link = &live_scopes; *link != nullptr; link = &(*link)->next_) {
    if (*link == this) {
      *link = this->next_;
      break;
    }
  }
  // No log here: once the timeout is short again, a log line sent over MQTT is no longer covered
  const uint32_t after_ms = longest_live_ms(configured_ms);
  if (this->timeout_ms_ > after_ms) {
    set_timeout(after_ms);
  }
}

}  // namespace esphome::watchdog
