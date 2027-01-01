#include "wifi_component.h"

#ifdef USE_WIFI
#ifdef USE_RP2

#include <cassert>

#include "lwip/dns.h"
#include "lwip/err.h"
#include "lwip/netif.h"
#include <AddrList.h>
#include <utility/CYW43shim.h>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"

namespace esphome::wifi {

ESPHOME_LOG_TAG(TAG, "wifi_pico_w");

// How far the station's join is; cyw43_wifi_link_status() reports CYW43_LINK_JOIN from the start of a join.
// NONE includes a join that is still running; LEAVING lasts until the next join, even once the link is down.
enum class StaJoin : uint8_t { STA_JOIN_NONE, STA_JOIN_LEAVING, STA_JOIN_DONE };
// About 1.4 s was seen when the old AP was gone
static constexpr uint32_t LEAVE_TIMEOUT_MS = 5000;
// After a leave during a scan the radio still takes an early join for a roam of the old link, which then fails. On a
// Pico W 100 ms was too short in 2 of 8 tries, 500 ms in none.
static constexpr uint32_t JOIN_DELAY_MS = 500;
// All four are also written in the driver's context.
static volatile StaJoin s_sta_join{};       // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static volatile bool s_sta_link_up{false};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static volatile uint32_t s_link_down_at{};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// Whether the current network has no password
static volatile bool s_sta_open{false};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t s_leave_started = 0;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_left_during_scan = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// Join that waits for the old link to end
static RAMUniquePtr<WiFiAP> s_pending_join;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// The radio drops a join that starts before it has reported the old link as down, and a scan holds that report back.
static bool is_sta_leaving() {
  if (s_sta_join != StaJoin::STA_JOIN_LEAVING || !s_sta_link_up)
    return false;
  if (App.get_loop_component_start_time() - s_leave_started <= LEAVE_TIMEOUT_MS)
    return true;
  ESP_LOGD(TAG, "Link still up, going on");
  s_sta_link_up = false;
  return false;
}

static bool must_join_wait() {
  if (is_sta_leaving())
    return true;
  const uint32_t link_down_at = s_link_down_at;  // read before the clock, the driver can write it at any time
  return s_left_during_scan && s_sta_join == StaJoin::STA_JOIN_LEAVING && millis() - link_down_at < JOIN_DELAY_MS;
}

#ifdef USE_WIFI_AP
// How the radio deals with interference from other transmitters
static constexpr uint32_t INTERFERENCE_MODE_DEFAULT = 4;
// Unlike the default, keeps hearing the clients of the access point
static constexpr uint32_t INTERFERENCE_MODE_ACCESS_POINT = 3;

// Applies to the whole radio. It is lost, without an error, when no interface is up, and when the radio restarts.
static void set_interference_mode(uint32_t mode) {
  // The driver has no name for command 212; it takes the number times two, plus one to write
  static constexpr uint32_t SET_INTERFERENCE_MODE = 212 * 2 + 1;
  const int err =
      cyw43_ioctl(&cyw43_state, SET_INTERFERENCE_MODE, sizeof(mode), reinterpret_cast<uint8_t *>(&mode), CYW43_ITF_STA);
  if (err != 0) {
    ESP_LOGW(TAG, "Setting the interference mode failed: %d", err);
  }
}
#endif

// Check if STA is fully connected (WiFi joined + has IP address).
// Do NOT use WiFi.status() or WiFi.connected() for this — in AP-only mode they
// unconditionally return true regardless of STA state, causing false positives
// when the fallback AP is active.
static bool wifi_sta_connected() {
  int link = cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA);
  IPAddress local = WiFi.localIP();
  if (link == CYW43_LINK_JOIN && s_sta_join == StaJoin::STA_JOIN_DONE && local.isSet()) {
    // Verify the IP is a real STA IP, not the AP's IP leaking through
    IPAddress ap_ip = WiFi.softAPIP();
    if (local == ap_ip) {
      ESP_LOGV(TAG, "wifi_sta_connected: localIP %s matches AP IP, ignoring", local.toString().c_str());
      return false;
    }
    return true;
  }
  return false;
}

// Track previous state for detecting changes
static bool s_sta_was_connected = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_sta_had_ip = false;         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static size_t s_scan_result_count = 0;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

bool WiFiComponent::wifi_mode_(optional<bool> sta, optional<bool> ap) {
  if (sta.has_value()) {
    if (sta.value()) {
      cyw43_wifi_set_up(&cyw43_state, CYW43_ITF_STA, true, CYW43_COUNTRY_WORLDWIDE);
    } else {
      // Leave the STA network so the radio is free for scanning.
      this->wifi_disconnect_();
    }
  }

  if (ap.has_value()) {
    if (ap.value()) {
      cyw43_wifi_set_up(&cyw43_state, CYW43_ITF_AP, true, CYW43_COUNTRY_WORLDWIDE);
    } else {
#ifdef USE_WIFI_AP
      // While the access point is still up, so that an interface is up for certain
      if (this->ap_started_)
        set_interference_mode(INTERFERENCE_MODE_DEFAULT);
      // Takes down the Arduino AP interface and its DHCP server; a later beginAP() is refused
      // while they are still up
      WiFi.disconnectAP();
#endif
      cyw43_wifi_set_up(&cyw43_state, CYW43_ITF_AP, false, CYW43_COUNTRY_WORLDWIDE);
    }
    this->ap_started_ = ap.value();
  }
  return true;
}

bool WiFiComponent::wifi_apply_power_save_() {
  uint32_t pm;
  switch (this->power_save_) {
    case WIFI_POWER_SAVE_NONE:
      pm = CYW43_NONE_PM;
      break;
    case WIFI_POWER_SAVE_LIGHT:
      pm = CYW43_DEFAULT_PM;
      break;
    case WIFI_POWER_SAVE_HIGH:
      pm = CYW43_AGGRESSIVE_PM;
      break;
  }
  int ret = cyw43_wifi_pm(&cyw43_state, pm);
  bool success = ret == 0;
#ifdef USE_WIFI_POWER_SAVE_LISTENERS
  if (success)
    this->power_save_callbacks_.call(this->power_save_);
#endif
  return success;
}

// TODO: The driver doesn't seem to have an API for this
bool WiFiComponent::wifi_apply_output_power_(float output_power) { return true; }

bool WiFiComponent::wifi_sta_connect_(const WiFiAP &ap) {
  if (s_sta_link_up && s_sta_join != StaJoin::STA_JOIN_LEAVING)
    this->wifi_disconnect_();
  if (must_join_wait()) {
    // wifi_loop_() joins once the radio is ready for it
    s_pending_join = RAMAllocator<WiFiAP>().make_unique(ap);
    return s_pending_join != nullptr;
  }
  s_pending_join.reset();
#ifdef USE_WIFI_MANUAL_IP
  if (!this->wifi_sta_ip_config_(ap.get_manual_ip()))
    return false;
#else
  if (!this->wifi_sta_ip_config_({}))
    return false;
#endif

  // With only the access point started, the framework would open another access point with this name instead of
  // joining. This only sets its mode; the access point keeps running.
  if (WiFi.getMode() == WIFI_AP)
    WiFi.mode(WIFI_AP_STA);

  // Use beginNoBlock to avoid WiFi.begin()'s wait loop of up to 20 seconds. CYW43::begin() normally
  // returns while the join is still running; s_sta_join tells when it is done.
  s_sta_join = StaJoin::STA_JOIN_NONE;
  auto ret = WiFi.beginNoBlock(ap.ssid_.c_str(), ap.password_.c_str(), ap.get_bssid().data());
  {
    // This has to come after beginNoBlock(), which adds the interface with its link already up. DHCP then sends its
    // first request before the join is done and waits seconds to retry. With the link down, the driver sets it up
    // after the join, and DHCP starts again at once.
    LwIPLock lock;  // the driver must not finish the join between the check and the call
    if (s_sta_join != StaJoin::STA_JOIN_DONE)
      netif_set_link_down(CYW43::_netif);
  }
  return ret != WL_IDLE_STATUS;
}

bool WiFiComponent::wifi_sta_pre_setup_() { return this->wifi_mode_(true, {}); }

bool WiFiComponent::wifi_sta_ip_config_(const optional<ManualIP> &manual_ip) {
  if (!manual_ip.has_value()) {
    return true;
  }

  IPAddress ip_address = manual_ip->static_ip;
  IPAddress gateway = manual_ip->gateway;
  IPAddress subnet = manual_ip->subnet;

  IPAddress dns = manual_ip->dns1;

  WiFi.config(ip_address, dns, gateway, subnet);
  return true;
}

bool WiFiComponent::wifi_apply_hostname_() {
  // Set in wifi_pre_setup_(): setHostname() renews DHCP on running interfaces, which breaks a DHCP client that is
  // still waiting for its first address
  return true;
}
const char *get_auth_mode_str(uint8_t mode) {
  // TODO:
  return "UNKNOWN";
}
const char *get_disconnect_reason_str(uint8_t reason) {
  // TODO:
  return "UNKNOWN";
}

WiFiSTAConnectStatus WiFiComponent::wifi_sta_connect_status_() const {
  if (s_pending_join != nullptr)
    return WiFiSTAConnectStatus::CONNECTING;
  // Use cyw43_wifi_link_status instead of cyw43_tcpip_link_status because the Arduino
  // framework's __wrap_cyw43_cb_tcpip_init is a no-op — the SDK's internal netif
  // (cyw43_state.netif[]) is never initialized. cyw43_tcpip_link_status checks that netif's
  // flags and would only fall through to cyw43_wifi_link_status when the flags aren't set.
  // Using cyw43_wifi_link_status directly gives us the actual WiFi radio join state.
  int status = cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA);
  switch (status) {
    case CYW43_LINK_JOIN:
      // WiFi joined, check if STA has an IP address via wifi_sta_connected()
      if (wifi_sta_connected()) {
        return WiFiSTAConnectStatus::CONNECTED;
      }
      return WiFiSTAConnectStatus::CONNECTING;
    case CYW43_LINK_FAIL:
    case CYW43_LINK_BADAUTH:
      return WiFiSTAConnectStatus::ERROR_CONNECT_FAILED;
    case CYW43_LINK_NONET:
      return WiFiSTAConnectStatus::ERROR_NETWORK_NOT_FOUND;
    default:
      return WiFiSTAConnectStatus::IDLE;
  }
}

int WiFiComponent::s_wifi_scan_result(void *env, const cyw43_ev_scan_result_t *result) {
  global_wifi_component->wifi_scan_result_(env, result);
  return 0;
}

void WiFiComponent::wifi_scan_result_(void *env, const cyw43_ev_scan_result_t *result) {
  s_scan_result_count++;

  // CYW43 scan results have ssid as a 32-byte buffer that is NOT null-terminated.
  // Use ssid_len to create a properly terminated copy for string operations.
  uint8_t len = std::min(result->ssid_len, static_cast<uint8_t>(sizeof(result->ssid)));
  char ssid_buf[33];  // 32 max + null terminator
  memcpy(ssid_buf, result->ssid, len);
  ssid_buf[len] = '\0';

  // Skip networks that don't match any configured network (unless full results needed)
  if (!this->needs_full_scan_results_() && !this->matches_configured_network_(ssid_buf, result->bssid)) {
    this->log_discarded_scan_result_(ssid_buf, result->bssid, result->rssi, result->channel);
    return;
  }

  bssid_t bssid;
  std::copy(result->bssid, result->bssid + 6, bssid.begin());
  WiFiScanResult res(bssid, ssid_buf, len, result->channel, result->rssi, result->auth_mode != CYW43_AUTH_OPEN,
                     len == 0);
  // Compiles to nothing here; kept so every scan_result_ mutation holds the lock
  ScanResultsLock lock(this);
  if (std::find(this->scan_result_.begin(), this->scan_result_.end(), res) == this->scan_result_.end()) {
    this->scan_result_.push_back(res);
  }
}

bool WiFiComponent::wifi_scan_start_(bool passive) {
  // Also when refused: old results must not end the new scan
  this->scan_done_ = false;
  // check_scanning_finished() asks again
  if (is_sta_leaving())
    return false;
  // Compiles to nothing here; kept so every scan_result_ mutation holds the lock
  ScanResultsLock lock(this);
  this->scan_result_.clear();
  s_scan_result_count = 0;
  cyw43_wifi_scan_options_t scan_options = {0};
  scan_options.scan_type = passive ? 1 : 0;
  int err = cyw43_wifi_scan(&cyw43_state, &scan_options, nullptr, &s_wifi_scan_result);
  if (err) {
    ESP_LOGV(TAG, "cyw43_wifi_scan failed");
  }
  return err == 0;
}

#ifdef USE_WIFI_AP
bool WiFiComponent::wifi_ap_ip_config_(const optional<ManualIP> &manual_ip) {
  // AP IP is configured by WiFi.beginAP() internally using defaults (192.168.4.1).
  // Manual AP IP has never worked on RP2040 — WiFi.config() configures the STA
  // interface, not the AP. This is now rejected at config validation time.
  return true;
}

bool WiFiComponent::wifi_start_ap_(const WiFiAP &ap) {
  if (!this->wifi_mode_({}, true))
    return false;
#ifdef USE_WIFI_MANUAL_IP
  if (!this->wifi_ap_ip_config_(ap.get_manual_ip())) {
    ESP_LOGV(TAG, "wifi_ap_ip_config_ failed");
    return false;
  }
#else
  if (!this->wifi_ap_ip_config_({})) {
    ESP_LOGV(TAG, "wifi_ap_ip_config_ failed");
    return false;
  }
#endif

  // Pass nullptr for empty password — CYW43 uses the password pointer (not length)
  // to choose between OPEN and WPA2 auth mode.
  const char *ap_password = ap.password_.empty() ? nullptr : ap.password_.c_str();
  if (WiFi.beginAP(ap.ssid_.c_str(), ap_password, ap.has_channel() ? ap.get_channel() : 1) != WL_CONNECTED) {
    ESP_LOGW(TAG, "beginAP failed");
    return false;
  }

  // By default the radio can stop hearing a client for minutes, so the setup page does not load. Only after
  // beginAP(), which would undo it.
  set_interference_mode(INTERFERENCE_MODE_ACCESS_POINT);

  return true;
}

network::IPAddress WiFiComponent::wifi_soft_ap_ip() { return {(const ip_addr_t *) WiFi.softAPIP()}; }

#endif  // USE_WIFI_AP

bool WiFiComponent::wifi_disconnect_() {
  // Use cyw43_wifi_leave() directly instead of WiFi.disconnect().
  // WiFi.disconnect() sets _wifiHWInitted=false in the Arduino framework. beginAP()
  // uses _wifiHWInitted to determine AP+STA vs AP-only mode — with it false,
  // beginAP() enters AP-only mode (IP 192.168.42.1) instead of AP_STA mode
  // (IP 192.168.4.1).
  s_pending_join.reset();
  if (s_sta_join != StaJoin::STA_JOIN_LEAVING) {
    s_sta_join = StaJoin::STA_JOIN_LEAVING;
    s_leave_started = App.get_loop_component_start_time();
    s_left_during_scan = cyw43_wifi_scan_active(&cyw43_state);
  }
  cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
  return true;
}

bssid_t WiFiComponent::wifi_bssid() {
  bssid_t bssid{};
  WiFi.BSSID(bssid.data());  // leaves it at zero when not associated
  return bssid;
}
const char *WiFiComponent::wifi_ssid_to(std::span<char, SSID_BUFFER_SIZE> buffer) {
  // TODO: Find direct CYW43 API to avoid Arduino String allocation
  String ssid = WiFi.SSID();
  size_t len = std::min(static_cast<size_t>(ssid.length()), SSID_BUFFER_SIZE - 1);
  memcpy(buffer.data(), ssid.c_str(), len);
  buffer[len] = '\0';
  return buffer.data();
}
// WiFi.RSSI() and WiFi.channel() ignore a failed read and return an uninitialized value, so ask the driver instead
int8_t WiFiComponent::wifi_rssi() {
  int32_t rssi;
  if (!this->is_connected_() || cyw43_wifi_get_rssi(&cyw43_state, &rssi) != 0)
    return WIFI_RSSI_DISCONNECTED;
  return rssi;
}
int32_t WiFiComponent::get_wifi_channel() {
  int32_t channel;
  if (!wifi_sta_connected() || cyw43_ioctl(&cyw43_state, CYW43_IOCTL_GET_CHANNEL, sizeof(channel),
                                           reinterpret_cast<uint8_t *>(&channel), CYW43_ITF_STA) != 0)
    return 0;
  return channel;
}

network::IPAddresses WiFiComponent::wifi_sta_ip_addresses() {
  network::IPAddresses addresses;
  uint8_t index = 0;
  // Filter out AP interface addresses — addrList includes all lwIP netifs.
  // The AP netif IP lingers even after the AP radio is disabled.
  IPAddress ap_ip = WiFi.softAPIP();
  for (const auto &addr : addrList) {
    IPAddress ip(addr.ipFromNetifNum());
    if (ip == ap_ip) {
      continue;
    }
    assert(index < addresses.size());
    addresses[index++] = ip;
  }
  return addresses;
}
network::IPAddress WiFiComponent::wifi_subnet_mask_() { return {(const ip_addr_t *) WiFi.subnetMask()}; }
network::IPAddress WiFiComponent::wifi_gateway_ip_() { return {(const ip_addr_t *) WiFi.gatewayIP()}; }
network::IPAddress WiFiComponent::wifi_dns_ip_(int num) {
  const ip_addr_t *dns_ip = dns_getserver(num);
  return network::IPAddress(dns_ip);
}

// Pico W uses polling for connection state detection.
// Connect state listener notifications are deferred until after the state machine
// transitions (in check_connecting_finished) so that conditions like wifi.connected
// return correct values in automations.
bool WiFiComponent::wifi_loop_() {
  // Handle scan completion
  // An OTA hold keeps a finished scan in STA_SCANNING; report it once. A refused scan is not a finished one.
  const bool scanning =
      this->state_ == WIFI_COMPONENT_STATE_STA_SCANNING ? this->scan_retry_slot_ == 0 : this->is_roaming_scan_active();
  if (scanning && !this->scan_done_ && !cyw43_wifi_scan_active(&cyw43_state)) {
    this->scan_done_ = true;
    bool needs_full = this->needs_full_scan_results_();
    ESP_LOGV(TAG, "Scan complete: %zu found, %zu stored%s", s_scan_result_count, this->scan_result_.size(),
             needs_full ? "" : " (filtered)");
#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
    this->notify_scan_results_listeners_();
#endif
  }

  if (s_pending_join != nullptr && !must_join_wait()) {
    this->action_started_ = App.get_loop_component_start_time();  // the join gets its whole timeout
    const auto ap = std::move(s_pending_join);
    // check_connecting_finished() reports a refused join
    this->error_from_callback_ = !this->wifi_sta_connect_(*ap);
  }

  // Poll for connection state changes
  // The arduino-pico WiFi library doesn't have event callbacks like ESP8266/ESP32,
  // so we need to poll the link status to detect state changes.
  bool is_connected = wifi_sta_connected();

  // Detect connection state change
  if (is_connected && !s_sta_was_connected) {
    // Just connected
    s_sta_was_connected = true;
    ESP_LOGV(TAG, "Connected");
    // The framework turns power saving off at the start of every join
    if (this->power_save_ != WIFI_POWER_SAVE_NONE)
      this->apply_radio_settings_();
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
    // Defer listener notification until state machine reaches STA_CONNECTED
    // This ensures wifi.connected condition returns true in listener automations
    this->pending_.connect_state = true;
#endif
    // For static IP configurations, notify IP listeners immediately as the IP is already configured
#if defined(USE_WIFI_IP_STATE_LISTENERS) && defined(USE_WIFI_MANUAL_IP)
    if (const WiFiAP *config = this->get_selected_sta_(); config && config->has_manual_ip()) {
      s_sta_had_ip = true;
      this->notify_ip_state_listeners_();
    }
#endif
  } else if (!is_connected && s_sta_was_connected) {
    // Just disconnected
    s_sta_was_connected = false;
    s_sta_had_ip = false;
    ESP_LOGV(TAG, "Disconnected");
    // Refresh is_connected() cache; driver link status reports disconnected.
    this->update_connected_state_();
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
    this->notify_disconnect_state_listeners_();
#endif
  }

  // Detect IP address changes (only when connected)
  if (is_connected) {
    // Check for any IP address (IPv4 or IPv6). The iterator comparison
    // operators take non-const references, so the temporaries need names.
    auto addr_it = addrList.begin();
    auto addr_end = addrList.end();
    bool has_ip = addr_it != addr_end;

    if (has_ip && !s_sta_had_ip) {
      // Just got IP address
      s_sta_had_ip = true;
      ESP_LOGV(TAG, "Got IP address");
#ifdef USE_WIFI_IP_STATE_LISTENERS
      this->notify_ip_state_listeners_();
#endif
    }
  }
  return true;
}

void WiFiComponent::wifi_pre_setup_() {
  // Before any interface starts, see wifi_apply_hostname_()
  WiFi.setHostname(App.get_name().c_str());
}

}  // namespace esphome::wifi

using esphome::wifi::s_link_down_at;
using esphome::wifi::s_sta_join;
using esphome::wifi::s_sta_link_up;
using esphome::wifi::s_sta_open;
using esphome::wifi::StaJoin;

// cyw43_state.wifi_join_state while joining and joined; the join steps seen so far are added as higher bits
static constexpr uint32_t JOIN_STATE_ACTIVE = 0x0001;
static constexpr uint32_t JOIN_STATE_KEYED = 0x0800;

// The driver hands every firmware event to cyw43_cb_process_async_event. Runs in the driver's context.
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
// Names are mandated by the --wrap linker mechanism.
extern "C" void __real_cyw43_cb_process_async_event(void *cb_data, const cyw43_async_event_t *ev);
extern "C" void __wrap_cyw43_cb_process_async_event(void *cb_data, const cyw43_async_event_t *ev) {
#ifdef USE_WIFI_AP
  // Firmware event id the driver header leaves out
  static constexpr uint32_t AP_STATION_ASSOC_IND = 8;
  // The driver ignores the AP station events, so they are counted here before it sees them. Verified with
  // arduino-pico 6.1.1 on a Pico 2W: a join gives AUTH_IND then ASSOC_IND, a leave gives DISASSOC_IND.
  if (ev->interface == CYW43_ITF_AP) {
    switch (ev->event_type) {
      case AP_STATION_ASSOC_IND:
        // A refused association carries its status here and has no leave event to balance it. A
        // reassociation comes from a station that is already counted, whether or not its leave was seen.
        if (ev->status == CYW43_STATUS_SUCCESS)
          esphome::wifi::global_wifi_component->ap_clients_++;
        break;
      case CYW43_EV_DISASSOC_IND:
      case CYW43_EV_DEAUTH_IND:
        if (esphome::wifi::global_wifi_component->ap_clients_ > 0)
          esphome::wifi::global_wifi_component->ap_clients_--;
        break;
    }
  }
#endif
  // Open networks have no key exchange. The step is marked as done here and not at the start of the join, because
  // CYW43::begin() returns early only while no step is done.
  if (s_sta_open && ev->interface == CYW43_ITF_STA && ev->event_type == CYW43_EV_AUTH &&
      ev->status == CYW43_STATUS_SUCCESS) {
    cyw43_state.wifi_join_state |= JOIN_STATE_KEYED;
  }
  // Link down is the last event of a link
  if (ev->event_type == CYW43_EV_LINK && ev->interface == CYW43_ITF_STA) {
    s_sta_link_up = (ev->flags & 1) != 0;
    if (!s_sta_link_up)
      s_link_down_at = esphome::millis();
  }
  const uint32_t before = cyw43_state.wifi_join_state;
  // Once the join is done this sends a DHCP request, which overwrites the event: do not read ev after it
  __real_cyw43_cb_process_async_event(cb_data, ev);
  if (s_sta_join == StaJoin::STA_JOIN_LEAVING)
    return;
  if (cyw43_state.pend_rejoin_wpa)
    s_sta_open = false;  // the AP asked for encryption
  const uint32_t state = cyw43_state.wifi_join_state;
  if (cyw43_state.pend_rejoin ||
      (state != before && cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_JOIN)) {
    // Failed, or the driver is about to join again on its own
    s_sta_join = StaJoin::STA_JOIN_NONE;
  } else if (before != JOIN_STATE_ACTIVE && state == JOIN_STATE_ACTIVE) {
    // The event that completes the last step clears the steps again
    s_sta_join = StaJoin::STA_JOIN_DONE;
  }
}

extern "C" int __real_cyw43_ll_wifi_join(cyw43_ll_t *self, size_t ssid_len, const uint8_t *ssid, size_t key_len,
                                         const uint8_t *key, uint32_t auth_type, const uint8_t *bssid,
                                         uint32_t channel);
// The framework joins with a WPA2 key even when the password is empty. Passing it a null password instead makes
// CYW43::begin() wait for the join without a time limit.
extern "C" int __wrap_cyw43_ll_wifi_join(cyw43_ll_t *self, size_t ssid_len, const uint8_t *ssid, size_t key_len,
                                         const uint8_t *key, uint32_t auth_type, const uint8_t *bssid,
                                         uint32_t channel) {
  if (key_len == 0)
    auth_type = CYW43_AUTH_OPEN;
  const int ret = __real_cyw43_ll_wifi_join(self, ssid_len, ssid, key_len, key, auth_type, bssid, channel);
  // Not before the call: it also handles events, which can still finish the previous join
  s_sta_open = key_len == 0;
  s_sta_join = StaJoin::STA_JOIN_NONE;
  return ret;
}
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
#endif
#endif
