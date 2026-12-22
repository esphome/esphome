#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/wifi/wifi_component.h"
#if defined(USE_WIFI) && defined(USE_TEXT_SENSOR)
#include "esphome/components/text_sensor/text_sensor.h"
#include <array>
#include <span>

namespace esphome::wifi_info {

#ifdef USE_WIFI_IP_STATE_LISTENERS
class IPAddressWiFiInfo final : public Component, public text_sensor::TextSensor {
 public:
  void setup() override;
  void dump_config() override;
#ifdef WIFI_INFO_IP_SENSOR_COUNT
  void add_ip_sensors(uint8_t index, text_sensor::TextSensor *s) { this->ip_sensors_[index] = s; }
#endif

 protected:
  void on_ip_state_(const network::IPAddresses &ips, const network::IPAddress &dns1, const network::IPAddress &dns2);
#ifdef WIFI_INFO_IP_SENSOR_COUNT
  // Sized to the highest configured address_N
  std::array<text_sensor::TextSensor *, WIFI_INFO_IP_SENSOR_COUNT> ip_sensors_{};
#endif
};

class DNSAddressWifiInfo final : public Component, public text_sensor::TextSensor {
 public:
  void setup() override;
  void dump_config() override;

 protected:
  void on_ip_state_(const network::IPAddresses &ips, const network::IPAddress &dns1, const network::IPAddress &dns2);
};
#endif  // USE_WIFI_IP_STATE_LISTENERS

#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
class ScanResultsWiFiInfo final : public Component, public text_sensor::TextSensor {
 public:
  void setup() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }
  void dump_config() override;

 protected:
  void on_wifi_scan_results_(const wifi::wifi_scan_vector_t<wifi::WiFiScanResult> &results);
};
#endif  // USE_WIFI_SCAN_RESULTS_LISTENERS

#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
class SSIDWiFiInfo final : public Component, public text_sensor::TextSensor {
 public:
  void setup() override;
  void dump_config() override;

 protected:
  void on_wifi_connect_state_(StringRef ssid, std::span<const uint8_t, 6> bssid);
};

class BSSIDWiFiInfo final : public Component, public text_sensor::TextSensor {
 public:
  void setup() override;
  void dump_config() override;

 protected:
  void on_wifi_connect_state_(StringRef ssid, std::span<const uint8_t, 6> bssid);
};
#endif  // USE_WIFI_CONNECT_STATE_LISTENERS

#ifdef USE_WIFI_POWER_SAVE_LISTENERS
class PowerSaveModeWiFiInfo final : public Component, public text_sensor::TextSensor {
 public:
  void setup() override;
  void dump_config() override;

 protected:
  void on_wifi_power_save_(wifi::WiFiPowerSaveMode mode);
};
#endif  // USE_WIFI_POWER_SAVE_LISTENERS

class MacAddressWifiInfo final : public Component, public text_sensor::TextSensor {
 public:
  void setup() override {
    char mac_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    this->publish_state(get_mac_address_pretty_into_buffer(mac_s));
  }
  void dump_config() override;
};

}  // namespace esphome::wifi_info
#endif
