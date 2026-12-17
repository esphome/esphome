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

// Scopes can overlap, nested on one task or on different tasks, so the watchdog follows the longest live
// scope and goes back to the configured timeout when none is left. Nothing logs under the lock: a log line
// sent over MQTT publishes through another scope.
static Mutex &scope_lock() {
  static Mutex lock;
  return lock;
}
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
static WatchdogManager *live_scopes = nullptr;
static uint32_t applied_timeout_ms = 0;  // 0 until a scope first changes it: the configured timeout
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

WatchdogManager::WatchdogManager(uint32_t timeout_ms) {
  const uint32_t configured_ms = get_timeout_();
  // Nothing to raise when the watchdog is off
  if (timeout_ms == 0 || configured_ms == 0) {
    return;
  }
  this->timeout_ms_ = timeout_ms;
  uint32_t changed_ms;
  {
    LockGuard guard(scope_lock());
    this->next_ = live_scopes;
    live_scopes = this;
    changed_ms = apply_longest_(configured_ms);
  }
  log_change_(changed_ms);
}

WatchdogManager::~WatchdogManager() {
  if (this->timeout_ms_ == 0) {
    return;
  }
  const uint32_t configured_ms = get_timeout_();
  uint32_t changed_ms;
  {
    LockGuard guard(scope_lock());
    for (WatchdogManager **link = &live_scopes; *link != nullptr; link = &(*link)->next_) {
      if (*link == this) {
        *link = this->next_;
        break;
      }
    }
    changed_ms = apply_longest_(configured_ms);
  }
  log_change_(changed_ms);
}

uint32_t WatchdogManager::apply_longest_(uint32_t configured_ms) {
  uint32_t longest_ms = configured_ms;
  for (const WatchdogManager *scope = live_scopes; scope != nullptr; scope = scope->next_) {
    longest_ms = std::max(longest_ms, scope->timeout_ms_);
  }
  const uint32_t applied_ms = applied_timeout_ms != 0 ? applied_timeout_ms : configured_ms;
  if (longest_ms == applied_ms) {
    return 0;
  }
  set_timeout_(longest_ms);
  applied_timeout_ms = longest_ms;
  return longest_ms;
}

void WatchdogManager::log_change_(uint32_t timeout_ms) {
  if (timeout_ms != 0) {
    ESP_LOGV(TAG, "Adjusting WDT to %" PRIu32 "ms", timeout_ms);
  }
}

void WatchdogManager::set_timeout_(uint32_t timeout_ms) {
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
