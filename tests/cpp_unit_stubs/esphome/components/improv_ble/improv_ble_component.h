#pragma once

// Stand-in for the Improv BLE component, which needs ESP32 BLE, so the wifi host tests reach its code paths.
#include <cstdint>

#include "esphome/components/wifi/wifi_component.h"

namespace esphome::improv_ble {

class ImprovBLEComponent {
 public:
  void start() { this->should_start_ = true; }
  void stop() {
    this->should_start_ = false;
    this->active_ = false;
  }
  /// What the real loop() does once its BLE service runs.
  void activate() {
    this->should_start_ = false;
    this->active_ = true;
    wifi::global_wifi_component->request_provisioning_scan();
  }
  bool is_active() const { return this->active_; }
  bool should_start() const { return this->should_start_; }
  uint32_t get_wifi_timeout() const { return UINT32_MAX; }

 protected:
  bool active_{false};
  bool should_start_{false};
};

inline ImprovBLEComponent *global_improv_component =
    nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::improv_ble
