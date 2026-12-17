#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/wifi/wifi_component.h"
#ifdef USE_WIFI
#include <span>
namespace esphome::wifi_signal {

class WiFiSignalSensor final : public sensor::Sensor, public PollingComponent {
 public:
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
  // Update RSSI on each connect and disconnect
  void setup() override {
    wifi::global_wifi_component->add_connect_state_callback(
        [this](StringRef, std::span<const uint8_t, 6>) { this->update(); });
  }
#endif
  void update() override {
    int8_t rssi = wifi::global_wifi_component->wifi_rssi();
    if (rssi != wifi::WIFI_RSSI_DISCONNECTED) {
      this->publish_state(rssi);
    }
  }
  void dump_config() override;

  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }
};

}  // namespace esphome::wifi_signal
#endif
