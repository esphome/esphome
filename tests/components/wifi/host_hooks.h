#pragma once

#include <cstring>
#include <string>
#include <vector>

#include "esphome/components/wifi/wifi_component.h"

namespace esphome::wifi::testing {

/// Feeds and records the stubbed platform hooks in host_hooks.cpp; tests reset it.
struct HostHooks {
  /// What the next scan finds.
  std::vector<WiFiScanResult> scan_results;
  int scans{0};
  /// SSID the last scan asked the driver to filter by; empty for a full scan.
  std::string scan_filter;
  /// What the next scan start returns.
  bool scan_start_ok{true};
  /// Whether a scan that starts also finishes at once.
  bool scan_finishes{true};
  int connects{0};
  WiFiAP last_connect{};
  /// What the next join start returns.
  bool connect_ok{true};
  /// What the station reports; CONNECTED also reports the last joined SSID.
  WiFiSTAConnectStatus connect_status{WiFiSTAConnectStatus::IDLE};
  /// What wifi_loop_() returns: true makes loop() refresh the cached connected state.
  bool events_processed{false};
  /// Times the station was switched off, as restart_adapter() does.
  int station_offs{0};
  /// What the next AP start returns, and how many were tried.
  bool ap_start_ok{true};
  int ap_starts{0};
  /// Output power values applied, in order.
  std::vector<float> output_powers;
  /// Times wifi_apply_power_save_() ran.
  int power_save_applies{0};
  /// Driver events the next wifi_loop_() delivers, as the ESP-IDF event queue does.
  bool sta_connected_event{false};
  bool sta_disconnected_event{false};
  bool got_ip_event{false};
  bool scan_done_event{false};
  /// Whether that scan ended early, without scan_results.
  bool scan_cut_off{false};
  /// What the driver reports for the station.
  bssid_t bssid{};
  int8_t rssi{WIFI_RSSI_DISCONNECTED};
  network::IPAddresses ip_addresses{};
  network::IPAddress dns[2]{};
};

extern HostHooks host_hooks;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

inline WiFiAP make_ap(const char *ssid) {
  WiFiAP ap;
  ap.set_ssid(ssid);
  ap.set_password("password1");
  return ap;
}

inline WiFiScanResult make_result(const char *ssid, const bssid_t &bssid, int8_t rssi = -50) {
  return WiFiScanResult(bssid, ssid, strlen(ssid), 6, rssi, true, false);
}

}  // namespace esphome::wifi::testing
