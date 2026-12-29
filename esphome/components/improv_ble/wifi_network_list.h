#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) || defined(USE_HOST)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>

#include <improv.h>

#include "esphome/components/wifi/scan_list.h"
#include "esphome/core/helpers.h"

namespace esphome::improv_ble {

// command + data length + trailing byte
static constexpr size_t RPC_RESPONSE_OVERHEAD = 3;
// A notification carries the ATT MTU minus its opcode and attribute handle
static constexpr uint16_t ATT_NOTIFY_OVERHEAD = 3;

// A list this old is replaced by a new scan, which also spaces out the scans clients can ask for
static constexpr uint32_t SCAN_MAX_AGE_MS = 10000;
// Accepted age while no scan can be started; an older list is not offered as current
static constexpr uint32_t SCAN_MAX_AGE_NO_SCAN_MS = 120000;

struct WiFiNetworkList {
  std::span<const uint8_t> response;
  uint8_t sent;    // networks in the response
  uint16_t found;  // networks that could be listed
};

/** Encode scan results as the one GET_WIFI_NETWORKS response that Improv BLE allows.
 *
 * Each network is three strings: SSID, RSSI and security. The strongest networks come first, one entry per SSID, and
 * one that does not fit a notification at this MTU is left out. A scan result only says whether a network needs a
 * key, so all secured networks are listed as WPA2. Templated for host tests.
 */
template<typename Results>
WiFiNetworkList build_wifi_network_list(const Results &results, uint16_t mtu,
                                        std::span<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf) {
  improv::RpcResponseBuilder builder(buf, improv::GET_WIFI_NETWORKS);
  const size_t max_size = std::min<size_t>(mtu - ATT_NOTIFY_OVERHEAD, improv::RPC_RESPONSE_MAX_SIZE);
  size_t size = RPC_RESPONSE_OVERHEAD;
  WiFiNetworkList list{};

  // Picks the entries in order of signal, so the results need no sorted copy
  decltype(&*std::begin(results)) last = nullptr;
  while (true) {
    decltype(last) next = nullptr;
    for (const auto &scan : results) {
      const int8_t rssi = scan.get_rssi();
      if (last != nullptr && (rssi > last->get_rssi() || (rssi == last->get_rssi() && &scan <= last)))
        continue;
      if (next == nullptr || rssi > next->get_rssi())
        next = &scan;
    }
    if (next == nullptr)
      break;
    last = next;

    const auto &ssid = next->get_ssid();
    bool with_auth = false;
    if (ssid.size() == 0 || !wifi::should_show_scan_entry(results, *next, with_auth))
      continue;
    list.found++;

    char rssi_buf[4];  // "-128", not terminated
    const size_t rssi_len = int8_to_str(rssi_buf, next->get_rssi()) - rssi_buf;
    const char *auth = with_auth ? "WPA2" : "NO";
    const size_t auth_len = with_auth ? 4 : 2;
    const size_t entry_size = 3 + ssid.size() + rssi_len + auth_len;
    if (size + entry_size > max_size)
      continue;
    size += entry_size;
    builder.add_string(ssid.c_str(), ssid.size());
    builder.add_string(rssi_buf, rssi_len);
    builder.add_string(auth, auth_len);
    list.sent++;
  }
  list.response = builder.finish();
  return list;
}

enum class WiFiListAction : uint8_t {
  WIFI_LIST_ACTION_SEND_RESULTS,  // the results wifi holds are recent
  WIFI_LIST_ACTION_SEND_EMPTY,    // nothing recent to list, and no scan can be started
  WIFI_LIST_ACTION_START_SCAN,    // start a scan; its end sends the reply
  WIFI_LIST_ACTION_WAIT,          // the running scan sends the reply
};

/** Decides when a network list request is answered, and whether the results wifi holds are recent enough to send.
 *
 * wifi reports only scans that found something. An empty or failed scan clears its results without a callback, and a
 * scan the driver refuses leaves the old ones in place, so the caller must end each scan with on_results() or, after a
 * timeout, on_timeout().
 */
class WiFiListRequest {
 public:
  WiFiListAction on_request(uint32_t now, bool has_results, bool can_scan) {
    if (this->is_recent_(now, has_results, can_scan ? SCAN_MAX_AGE_MS : SCAN_MAX_AGE_NO_SCAN_MS))
      return WiFiListAction::WIFI_LIST_ACTION_SEND_RESULTS;
    if (!this->scanning_ && !can_scan)
      return WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY;
    this->reply_pending_ = true;
    return this->scanning_ ? WiFiListAction::WIFI_LIST_ACTION_WAIT : WiFiListAction::WIFI_LIST_ACTION_START_SCAN;
  }

  /// Whether to scan ahead of the request a client is about to send.
  bool should_prescan(uint32_t now, bool has_results, bool can_scan) const {
    return can_scan && !this->scanning_ && !this->is_recent_(now, has_results, SCAN_MAX_AGE_MS);
  }

  void on_scan_started() { this->scanning_ = true; }

  /// New results from any scan. `complete` is false if they may hold only the configured networks.
  /// Returns whether a client waits for them.
  bool on_results(uint32_t now, bool complete) {
    this->results_time_ = now;
    this->results_valid_ = complete;
    return this->end_scan_();
  }

  /// The scan never reported. Returns whether a client waits; it must get an empty list, because wifi may still hold
  /// the results of an earlier scan.
  bool on_timeout() {
    this->results_valid_ = false;
    return this->end_scan_();
  }

  void cancel_reply() { this->reply_pending_ = false; }

 protected:
  bool is_recent_(uint32_t now, bool has_results, uint32_t max_age) const {
    return this->results_valid_ && has_results && now - this->results_time_ < max_age;
  }

  bool end_scan_() {
    const bool reply = this->reply_pending_;
    this->scanning_ = false;
    this->reply_pending_ = false;
    return reply;
  }

  uint32_t results_time_{0};
  bool results_valid_{false};
  bool scanning_{false};
  bool reply_pending_{false};
};

}  // namespace esphome::improv_ble

#endif
