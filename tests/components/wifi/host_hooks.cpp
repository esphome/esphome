// Host stand-ins for the platform hooks wifi_component.cpp calls, so the retry logic links and runs in a gtest.
#include "host_hooks.h"

#include <cstdio>
#include <utility>

#include "esphome/core/string_ref.h"

#ifdef USE_WIFI

namespace esphome::wifi {

namespace testing {
HostHooks host_hooks;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace testing

using testing::host_hooks;

bool WiFiComponent::wifi_mode_(optional<bool> sta, optional<bool> ap) {
  if (sta.has_value() && !*sta)
    host_hooks.station_offs++;
  return true;
}
bool WiFiComponent::wifi_sta_pre_setup_() { return true; }
bool WiFiComponent::wifi_apply_output_power_(float output_power) {
  host_hooks.output_powers.push_back(output_power);
  return true;
}
bool WiFiComponent::wifi_apply_power_save_() {
  host_hooks.power_save_applies++;
#ifdef USE_WIFI_POWER_SAVE_LISTENERS
  this->power_save_callbacks_.call(this->power_save_);
#endif
  return true;
}
bool WiFiComponent::wifi_apply_hostname_() { return true; }
void WiFiComponent::wifi_pre_setup_() {}
// Delivers the queued driver events the way the ESP-IDF event handler does
bool WiFiComponent::wifi_loop_() {
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
  if (std::exchange(host_hooks.sta_connected_event, false))
    this->pending_.connect_state = true;
  if (std::exchange(host_hooks.sta_disconnected_event, false)) {
    this->update_connected_state_();
    this->notify_disconnect_state_listeners_();
  }
#endif
#ifdef USE_WIFI_IP_STATE_LISTENERS
  if (std::exchange(host_hooks.got_ip_event, false))
    this->notify_ip_state_listeners_();
#endif
  if (std::exchange(host_hooks.scan_done_event, false)) {
    this->scan_result_.init(host_hooks.scan_results.size());
    if (!host_hooks.scan_cut_off) {
      for (const auto &res : host_hooks.scan_results)
        this->scan_result_.push_back(res);
    }
    this->scan_done_ = true;
  }
  return host_hooks.events_processed;
}

bool WiFiComponent::wifi_sta_connect_(const WiFiAP &ap) {
  host_hooks.connects++;
  host_hooks.last_connect = ap;
  return host_hooks.connect_ok;
}

WiFiSTAConnectStatus WiFiComponent::wifi_sta_connect_status_() const { return host_hooks.connect_status; }
// Only completed scans deliver results, as a platform scan-done callback would.
bool WiFiComponent::wifi_scan_start_(bool passive) {
  host_hooks.scans++;
  const char *filter = this->scan_driver_filter_();
  host_hooks.scan_filter = filter == nullptr ? "" : filter;
  if (!host_hooks.scan_start_ok)
    return false;
  this->scan_driver_filtered_ = filter != nullptr;
  this->scan_done_ = false;
  if (!host_hooks.scan_finishes)
    return true;
  this->scan_result_.init(host_hooks.scan_results.size());
  const bool needs_full = this->needs_full_scan_results_();
  for (const auto &res : host_hooks.scan_results) {
    if (needs_full || this->matches_configured_network_(res.get_ssid().c_str(), res.get_bssid().data()))
      this->scan_result_.push_back(res);
  }
  this->scan_done_ = true;
#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
  this->notify_scan_results_listeners_();
#endif
  return true;
}
bool WiFiComponent::wifi_disconnect_() { return true; }
bool WiFiComponent::wifi_start_ap_(const WiFiAP &ap) {
  host_hooks.ap_starts++;
  return host_hooks.ap_start_ok;
}
network::IPAddress WiFiComponent::wifi_soft_ap_ip() { return {}; }

network::IPAddresses WiFiComponent::wifi_sta_ip_addresses() { return host_hooks.ip_addresses; }
const char *WiFiComponent::wifi_ssid_to(std::span<char, SSID_BUFFER_SIZE> buffer) {
  // Report the network the component last asked to join, also when that failed, as ESP8266 and the Pico W do
  const StringRef ssid = host_hooks.last_connect.get_ssid();
  snprintf(buffer.data(), buffer.size(), "%.*s", static_cast<int>(ssid.size()), ssid.data());
  return buffer.data();
}
bssid_t WiFiComponent::wifi_bssid() { return host_hooks.bssid; }
int8_t WiFiComponent::wifi_rssi() { return host_hooks.rssi; }
int32_t WiFiComponent::get_wifi_channel() { return 0; }
network::IPAddress WiFiComponent::wifi_subnet_mask_() { return {}; }
network::IPAddress WiFiComponent::wifi_gateway_ip_() { return {}; }
network::IPAddress WiFiComponent::wifi_dns_ip_(int num) { return host_hooks.dns[num]; }

}  // namespace esphome::wifi

#endif  // USE_WIFI
