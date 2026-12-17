#include "watchdog.h"

#include "esphome/core/application.h"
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

#ifdef USE_ESP32_TASK_WDT
// The timeout in effect, so a scope that ends inside another restores the outer one
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t current_timeout_ms = (uint32_t) CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
#endif

WatchdogManager::WatchdogManager(uint32_t timeout_ms) {
  const uint32_t current_ms = this->get_timeout_();
  // A scope never shortens the timeout an outer scope set
  if (timeout_ms == 0 || timeout_ms <= current_ms) {
    return;
  }
  this->timeout_ms_ = timeout_ms;
  this->saved_timeout_ms_ = current_ms;
  this->set_timeout_(timeout_ms);
}

WatchdogManager::~WatchdogManager() {
  if (this->timeout_ms_ == 0) {
    return;
  }
  this->set_timeout_(this->saved_timeout_ms_);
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
  current_timeout_ms = timeout_ms;
#endif  // USE_ESP32_TASK_WDT

#ifdef USE_RP2
  watchdog_enable(timeout_ms, true);
#endif
}

uint32_t WatchdogManager::get_timeout_() {
  uint32_t timeout_ms = 0;

#ifdef USE_ESP32_TASK_WDT
  timeout_ms = current_timeout_ms;
#endif  // USE_ESP32_TASK_WDT

#ifdef USE_RP2
  timeout_ms = watchdog_get_count() / 1000;
#endif

  ESP_LOGVV(TAG, "get_timeout: %" PRIu32 "ms", timeout_ms);

  return timeout_ms;
}

}  // namespace esphome::watchdog
