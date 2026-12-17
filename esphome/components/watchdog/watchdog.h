#pragma once

#include "esphome/core/defines.h"

#include <cstdint>

namespace esphome::watchdog {

class WatchdogManager {
 public:
  WatchdogManager(uint32_t timeout_ms);
  ~WatchdogManager();
  // Live scopes are linked into a list, so a scope never moves
  WatchdogManager(const WatchdogManager &) = delete;
  WatchdogManager &operator=(const WatchdogManager &) = delete;

 private:
  /// The timeout the firmware is configured with; 0 when the watchdog is off.
  static uint32_t get_timeout_();
  static void set_timeout_(uint32_t timeout_ms);
  /// Sets the longest live scope's timeout, at least the configured one; returns it if it changed, else 0.
  static uint32_t apply_longest_(uint32_t configured_ms);
  static void log_change_(uint32_t timeout_ms);

  WatchdogManager *next_{nullptr};
  uint32_t timeout_ms_{0};
};

}  // namespace esphome::watchdog
