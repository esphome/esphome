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
  /// The longest timeout among the live scopes, at least the configured one. Called with the lock held.
  static uint32_t longest_live_ms(uint32_t configured_ms);

  WatchdogManager *next_{nullptr};
  uint32_t timeout_ms_{0};
};

}  // namespace esphome::watchdog
