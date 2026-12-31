#pragma once

#include "esphome/core/defines.h"

#include <cstdint>

namespace esphome::watchdog {

class WatchdogManager {
 public:
  WatchdogManager(uint32_t timeout_ms);
  ~WatchdogManager();
  // Scopes restore in strict LIFO order, so one must never be duplicated
  WatchdogManager(const WatchdogManager &) = delete;
  WatchdogManager &operator=(const WatchdogManager &) = delete;

 private:
#if defined(USE_ESP32_TASK_WDT) || defined(USE_RP2) || defined(USE_LIBRETINY)
  uint32_t saved_timeout_ms_{0};
#endif
};

}  // namespace esphome::watchdog
