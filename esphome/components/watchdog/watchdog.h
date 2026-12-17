#pragma once

#include "esphome/core/defines.h"

#include <cstdint>

namespace esphome::watchdog {

class WatchdogManager {
 public:
  WatchdogManager(uint32_t timeout_ms);
  ~WatchdogManager();

 private:
  /// The timeout the firmware is configured with; 0 when the watchdog is off.
  uint32_t get_timeout_();
  void set_timeout_(uint32_t timeout_ms);

  uint32_t timeout_ms_{0};
};

}  // namespace esphome::watchdog
