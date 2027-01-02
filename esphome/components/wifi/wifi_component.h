#pragma once

#include "esphome/core/defines.h"
#ifdef USE_WIFI
#include "esphome/components/network/ip_address.h"
#ifdef USE_WIFI_BAND_MODE_SELECT
#include "esphome/components/select/select.h"
#endif
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/progmem.h"
#ifdef USE_ESP32
#include "esphome/core/lock_free_queue.h"
#endif
#if defined(USE_LIBRETINY) && defined(ESPHOME_THREAD_MULTI_ATOMICS)
#include "esphome/core/lock_free_queue.h"
#elif defined(USE_LIBRETINY) && defined(ESPHOME_THREAD_MULTI_NO_ATOMICS)
#include "esphome/core/freertos_queue.h"
#endif
#include "esphome/core/string_ref.h"

#if defined(USE_WIFI_AP) && defined(USE_OTA)
#include "esphome/components/ota/ota_backend.h"
#endif

#include <algorithm>
#include <atomic>
#include <limits>
#include <span>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef USE_LIBRETINY
#include <WiFi.h>
#endif

#if defined(USE_ESP32) && defined(USE_WIFI_WPA2_EAP)
#include <esp_eap_client.h>
#endif

#ifdef USE_ESP8266
#include <ESP8266WiFi.h>
#include <ESP8266WiFiType.h>

#endif

#ifdef USE_RP2
extern "C" {
#include "cyw43.h"
#include "cyw43_country.h"
#include "pico/cyw43_arch.h"
}

#include <WiFi.h>

#ifdef USE_WIFI_AP
// The linker routes the driver's firmware events here; wifi/__init__.py adds the wrap flag
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" void __wrap_cyw43_cb_process_async_event(void *cb_data, const cyw43_async_event_t *ev);
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
#endif
#endif

#if defined(USE_ESP32) && defined(SOC_WIFI_SUPPORT_5G)
#include <esp_wifi_types.h>
#endif

#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#endif

#ifdef USE_ESP32
// Forward declaration matching esp_netif's own typedef; avoids pulling esp_netif.h
// into this widely-included header.
using esp_netif_t = struct esp_netif_obj;
#endif

namespace esphome::wifi {

/// Sentinel value for RSSI when WiFi is not connected
static constexpr int8_t WIFI_RSSI_DISCONNECTED = -127;

/// Buffer size for SSID (IEEE 802.11 max 32 bytes + null terminator)
static constexpr size_t SSID_BUFFER_SIZE = 33;

struct SavedWifiSettings {
  char ssid[33];
  char password[65];
} PACKED;  // NOLINT

struct SavedWifiFastConnectSettings {
  uint8_t bssid[6];
  uint8_t channel;
  int8_t ap_index;
} PACKED;  // NOLINT

#ifdef USE_WIFI_LEASE_CACHE
// Checked on load; a zeroed record (version 0) means no cached lease.
static constexpr uint8_t SAVED_WIFI_LEASE_VERSION = 2;

// Cached DHCP lease. IPv4 fields in network byte order, times in seconds.
struct SavedWifiLeaseSettings {
  uint8_t version;
  int8_t ap_index;
  uint32_t ip;
  uint32_t netmask;
  uint32_t gateway;
  uint32_t dns1;
  uint32_t dns2;
  uint32_t lease_secs;
  uint32_t t1_renew;
  uint32_t ssid_hash;  // wifi.configure can put another network at the same index
  uint32_t saved_at;   // RTC-domain clock at capture; last, since flash writes ignore a change of it
} PACKED;              // NOLINT
#endif

enum WiFiComponentState : uint8_t {
  /** Nothing has been initialized yet. Internal AP, if configured, is disabled at this point. */
  WIFI_COMPONENT_STATE_OFF = 0,
  /** WiFi is disabled. */
  WIFI_COMPONENT_STATE_DISABLED,
  /** WiFi is in cooldown mode because something went wrong, scanning will begin after a short period of time. */
  WIFI_COMPONENT_STATE_COOLDOWN,
  /** WiFi is in STA-only mode and currently scanning for APs. */
  WIFI_COMPONENT_STATE_STA_SCANNING,
  /** WiFi is in STA(+AP) mode and currently connecting to an AP. */
  WIFI_COMPONENT_STATE_STA_CONNECTING,
  /** WiFi is in STA(+AP) mode and successfully connected. */
  WIFI_COMPONENT_STATE_STA_CONNECTED,
  /** WiFi is in AP-only mode and internal AP is already enabled. */
  WIFI_COMPONENT_STATE_AP,
};

enum class WiFiSTAConnectStatus : int {
  IDLE,
  CONNECTING,
  CONNECTED,
  ERROR_NETWORK_NOT_FOUND,
  ERROR_CONNECT_FAILED,
};

/// Tracks the current retry strategy/phase for WiFi connection attempts
enum class WiFiRetryPhase : uint8_t {
  /// Initial connection attempt (varies based on fast_connect setting)
  INITIAL_CONNECT,
#ifdef USE_WIFI_FAST_CONNECT
  /// Fast connect mode: cycling through configured APs (config-only, no scan)
  FAST_CONNECT_CYCLING_APS,
#endif
  /// Explicitly hidden networks (user marked as hidden, try before scanning)
  EXPLICIT_HIDDEN,
  /// Scan-based: connecting to best AP from scan results
  SCAN_CONNECTING,
  /// Retry networks not found in scan (might be hidden)
  RETRY_HIDDEN,
  /// Restarting WiFi adapter to clear stuck state
  RESTARTING_ADAPTER,
};

/// Tracks post-connect roaming state machine
enum class RoamingState : uint8_t {
  /// Not roaming, waiting for next check interval
  IDLE,
  /// Scanning for better AP
  SCANNING,
  /// Attempting to connect to better AP found in scan
  CONNECTING,
  /// Roam connection failed, reconnecting to any available AP
  RECONNECTING,
};

/// Controls how RETRY_HIDDEN phase selects networks to try
enum class RetryHiddenMode : uint8_t {
  /// Normal mode: scan completed, only try networks NOT visible in scan results
  /// (truly hidden networks that need probe requests)
  SCAN_BASED,
  /// Blind retry mode: scanning disabled (captive portal/improv active),
  /// try ALL configured networks sequentially without consulting scan results
  BLIND_RETRY,
};

/// Struct for setting static IPs in WiFiComponent.
struct ManualIP {
  network::IPAddress static_ip;
  network::IPAddress gateway;
  network::IPAddress subnet;
  network::IPAddress dns1;  ///< The first DNS server. 0.0.0.0 for default.
  network::IPAddress dns2;  ///< The second DNS server. 0.0.0.0 for default.
};

#ifdef USE_WIFI_MANUAL_IP
/// One MANUAL_IP_TABLE row: static IP, gateway, subnet, dns1 and dns2 as 4 octets each.
static constexpr size_t MANUAL_IP_ENTRY_SIZE = 20;
static constexpr uint8_t MANUAL_IP_NONE = 0xFF;
/// Every configured manual IP, generated by codegen (components/wifi/__init__.py) and kept in flash.
extern const uint8_t MANUAL_IP_TABLE[] PROGMEM;
#endif

#ifdef USE_WIFI_WPA2_EAP
struct EAPAuth {
  std::string identity;  // required for all auth types
  std::string username;
  std::string password;
  const char *ca_cert;  // optionally verify authentication server
  // used for EAP-TLS
  const char *client_cert;
  const char *client_key;
// used for EAP-TTLS
#ifdef USE_ESP32
  esp_eap_ttls_phase2_types ttls_phase_2;
#endif
};
#endif  // USE_WIFI_WPA2_EAP

using bssid_t = std::array<uint8_t, 6>;

// ESP32: unless the whole list is needed, a scan keeps only this many BSSIDs of the configured networks, the
// strongest ones
static constexpr size_t WIFI_SCAN_RESULT_LIMIT = 12 * WIFI_NETWORK_COUNT;

// RP2040's callback delivers results one at a time with no count, so it needs a growable vector
#if defined(USE_RP2)
template<typename T> using wifi_scan_vector_t = std::vector<T>;
#else
template<typename T> using wifi_scan_vector_t = FixedVector<T>;
#endif

// A consumer component (e.g. the captive portal) reads scan results from another
// task; guard them with a real lock only on platforms that actually run multiple
// threads. See ScanResultsLock below the WiFiComponent class.
#if defined(USE_WIFI_SCAN_RESULTS_LOCK) && !defined(ESPHOME_THREAD_SINGLE)
#define WIFI_SCAN_RESULTS_LOCK_ENABLED
#endif

/// 20-byte string: 18 chars inline + null, heap for longer. Always null-terminated.
/// Used internally for WiFi SSID/password storage to reduce heap fragmentation.
class CompactString {
 public:
  static constexpr uint8_t MAX_LENGTH = 127;
  static constexpr uint8_t INLINE_CAPACITY = 18;  // 18 chars + null terminator fits in 19 bytes

  CompactString() : length_(0), is_heap_(0) { this->storage_[0] = '\0'; }
  CompactString(const char *str, size_t len);
#ifdef USE_ESP8266
  /// Copy a string kept in flash with ESPHOME_F.
  static CompactString from_progmem(ProgmemStr str);
#endif
  CompactString(const CompactString &other);
  CompactString(CompactString &&other) noexcept;
  CompactString &operator=(const CompactString &other);
  CompactString &operator=(CompactString &&other) noexcept;
  ~CompactString();

  const char *data() const { return this->is_heap_ ? this->get_heap_ptr_() : this->storage_; }
  const char *c_str() const { return this->data(); }  // Always null-terminated
  size_t size() const { return this->length_; }
  bool empty() const { return this->length_ == 0; }

  /// Return a StringRef view of this string (zero-copy)
  StringRef ref() const { return StringRef(this->data(), this->size()); }

  bool operator==(const CompactString &other) const;
  bool operator!=(const CompactString &other) const { return !(*this == other); }
  bool operator==(const StringRef &other) const;
  bool operator!=(const StringRef &other) const { return !(*this == other); }
  bool operator==(const char *other) const { return *this == StringRef(other); }
  bool operator!=(const char *other) const { return !(*this == other); }

 protected:
  char *get_heap_ptr_() const {
    char *ptr;
    std::memcpy(&ptr, this->storage_, sizeof(ptr));
    return ptr;
  }
  void set_heap_ptr_(char *ptr) { std::memcpy(this->storage_, &ptr, sizeof(ptr)); }

  // Storage for string data. When is_heap_=0, contains the string directly (null-terminated).
  // When is_heap_=1, first sizeof(char*) bytes contain pointer to heap allocation.
  char storage_[INLINE_CAPACITY + 1];  // 19 bytes: 18 chars + null terminator
  uint8_t length_ : 7;                 // String length (0-127)
  uint8_t is_heap_ : 1;                // 1 if using heap pointer, 0 if using inline storage
  // Total size: 20 bytes (19 bytes storage + 1 byte bitfields)
};

static_assert(sizeof(CompactString) == 20, "CompactString must be exactly 20 bytes");
// CompactString is not trivially copyable (non-trivial destructor/copy for heap case).
// However, its layout has no self-referential pointers: storage_[] contains either inline
// data or an external heap pointer — never a pointer to itself. This is unlike libstdc++
// std::string SSO where _M_p points to _M_local_buf within the same object.
// This property allows memcpy-based permutation sorting where each element ends up in
// exactly one slot (no ownership duplication). These asserts document that layout property.
static_assert(std::is_standard_layout<CompactString>::value, "CompactString must be standard layout");
static_assert(!std::is_polymorphic<CompactString>::value, "CompactString must not have vtable");

class WiFiAP {
  friend class WiFiComponent;
  friend class WiFiScanResult;

 public:
  void set_ssid(const std::string &ssid) { this->ssid_ = CompactString(ssid.c_str(), ssid.size()); }
  void set_ssid(const char *ssid) { this->set_ssid(StringRef(ssid)); }
  void set_ssid(StringRef ssid) { this->ssid_ = CompactString(ssid.c_str(), ssid.size()); }
#ifdef USE_ESP8266
  void set_ssid(ProgmemStr ssid) { this->ssid_ = CompactString::from_progmem(ssid); }
#endif
  void set_bssid(const bssid_t &bssid) { this->bssid_ = bssid; }
  void clear_bssid() { this->bssid_ = {}; }
  void set_password(const std::string &password) { this->password_ = CompactString(password.c_str(), password.size()); }
  void set_password(const char *password) { this->set_password(StringRef(password)); }
  void set_password(StringRef password) { this->password_ = CompactString(password.c_str(), password.size()); }
#ifdef USE_ESP8266
  void set_password(ProgmemStr password) { this->password_ = CompactString::from_progmem(password); }
#endif
#ifdef USE_WIFI_WPA2_EAP
  void set_eap(optional<EAPAuth> eap_auth) { this->eap_ = std::move(eap_auth); }
#endif  // USE_WIFI_WPA2_EAP
  void set_channel(uint8_t channel) { this->channel_ = channel; }
  void clear_channel() { this->channel_ = 0; }
  void set_priority(int8_t priority) { priority_ = priority; }
#ifdef USE_WIFI_MANUAL_IP
  /// index is a row of MANUAL_IP_TABLE
  void set_manual_ip(uint8_t index) { this->manual_ip_index_ = index; }
#endif
  void set_hidden(bool hidden) { this->hidden_ = hidden; }
  StringRef get_ssid() const { return this->ssid_.ref(); }
  StringRef get_password() const { return this->password_.ref(); }
  const bssid_t &get_bssid() const { return this->bssid_; }
  bool has_bssid() const { return this->bssid_ != bssid_t{}; }
#ifdef USE_WIFI_WPA2_EAP
  const optional<EAPAuth> &get_eap() const { return this->eap_; }
#endif  // USE_WIFI_WPA2_EAP
  uint8_t get_channel() const { return this->channel_; }
  bool has_channel() const { return this->channel_ != 0; }
  int8_t get_priority() const { return priority_; }
#ifdef USE_WIFI_MANUAL_IP
  bool has_manual_ip() const { return this->manual_ip_index_ != MANUAL_IP_NONE; }
  optional<ManualIP> get_manual_ip() const;
#endif
  bool get_hidden() const { return this->hidden_; }

 protected:
  CompactString ssid_;
  CompactString password_;
#ifdef USE_WIFI_WPA2_EAP
  optional<EAPAuth> eap_;
#endif  // USE_WIFI_WPA2_EAP
  // Group small types together to minimize padding
  bssid_t bssid_{};     // 6 bytes, all zeros = any/not set
  uint8_t channel_{0};  // 1 byte, 0 = auto/not set
  int8_t priority_{0};  // 1 byte
  bool hidden_{false};  // 1 byte; WiFiAP is byte aligned unless EAP adds a 4 byte aligned member
#ifdef USE_WIFI_MANUAL_IP
  uint8_t manual_ip_index_{MANUAL_IP_NONE};
#endif
};

class WiFiScanResult {
  friend class WiFiComponent;

 public:
  WiFiScanResult(const bssid_t &bssid, const char *ssid, size_t ssid_len, uint8_t channel, int8_t rssi, bool with_auth,
                 bool is_hidden);

  bool matches(const WiFiAP &config) const;

  bool get_matches() const { return this->matches_; }
  void set_matches(bool matches) { this->matches_ = matches; }
  const bssid_t &get_bssid() const { return this->bssid_; }
  StringRef get_ssid() const { return this->ssid_.ref(); }
  uint8_t get_channel() const { return this->channel_; }
  int8_t get_rssi() const { return this->rssi_; }
  bool get_with_auth() const { return this->with_auth_; }
  bool get_is_hidden() const { return this->is_hidden_; }
  bool ssid_equals(const WiFiScanResult &other) const { return this->ssid_ == other.ssid_; }
  int8_t get_priority() const { return priority_; }
  void set_priority(int8_t priority) { priority_ = priority; }

  bool operator==(const WiFiScanResult &rhs) const;

 protected:
  bssid_t bssid_;
  uint8_t channel_;
  int8_t rssi_;
  CompactString ssid_;
  int8_t priority_{0};
  bool matches_{false};
  bool with_auth_;
  bool is_hidden_;
};

struct WiFiSTAPriority {
  bssid_t bssid;
  int8_t priority;
};

enum WiFiPowerSaveMode : uint8_t {
  WIFI_POWER_SAVE_NONE = 0,
  WIFI_POWER_SAVE_LIGHT,
  WIFI_POWER_SAVE_HIGH,
};

enum WifiMinAuthMode : uint8_t {
  WIFI_MIN_AUTH_MODE_WPA = 0,
  WIFI_MIN_AUTH_MODE_WPA2,
  WIFI_MIN_AUTH_MODE_WPA3,
};

#ifdef USE_WIFI_PHY_MODE
// Values 1-3 match ESP8266 SDK phy_mode_t (PHY_MODE_11B=1, PHY_MODE_11G=2, PHY_MODE_11N=3).
// AUTO leaves the SDK at its default (no wifi_set_phy_mode() call).
enum WiFi8266PhyMode : uint8_t {
  WIFI_8266_PHY_MODE_AUTO = 0,
  WIFI_8266_PHY_MODE_11B = 1,
  WIFI_8266_PHY_MODE_11G = 2,
  WIFI_8266_PHY_MODE_11N = 3,
};
#endif

#ifdef USE_ESP32
struct IDFWiFiEvent;
#endif

#ifdef USE_LIBRETINY
struct LTWiFiEvent;
#endif

/// Deprecated: pass bind_method<&MyClass::handler>(this) to WiFiComponent::add_ip_state_callback() instead.
class WiFiIPStateListener {
 public:
  virtual void on_ip_state(const network::IPAddresses &ips, const network::IPAddress &dns1,
                           const network::IPAddress &dns2) = 0;
};

/// Deprecated: pass bind_method<&MyClass::handler>(this) to WiFiComponent::add_scan_results_callback() instead.
class WiFiScanResultsListener {
 public:
  virtual void on_wifi_scan_results(const wifi_scan_vector_t<WiFiScanResult> &results) = 0;
};

/// Deprecated: pass bind_method<&MyClass::handler>(this) to WiFiComponent::add_connect_state_callback() instead.
class WiFiConnectStateListener {
 public:
  virtual void on_wifi_connect_state(StringRef ssid, std::span<const uint8_t, 6> bssid) = 0;
};

/// Deprecated: pass bind_method<&MyClass::handler>(this) to WiFiComponent::add_power_save_callback() instead.
class WiFiPowerSaveListener {
 public:
  virtual void on_wifi_power_save(WiFiPowerSaveMode mode) = 0;
};

// Scheduler ids
static constexpr uint32_t AP_HANDOVER_TIMEOUT_ID = 0;
static constexpr uint32_t LEASE_RENEW_TIMEOUT_ID = 1;
static constexpr uint32_t AP_DEAUTH_RETRY_TIMEOUT_ID = 2;
#if USE_NETWORK_IPV6 && (USE_NETWORK_MIN_IPV6_ADDR_COUNT > 0)
static constexpr uint32_t IPV6_RECOUNT_TIMEOUT_ID = 3;
#endif
static constexpr uint32_t POWER_SAVE_APPLY_TIMEOUT_ID = 4;

/// Whether the fallback AP can open before a scan started now would end. Still true for as long after it was due, as
/// the AP starts later in the loop pass than the scan; then false, so that an AP that cannot start does not stop
/// filtering.
constexpr bool fallback_ap_due_during_scan(uint32_t ap_timeout, uint32_t since_connected) {
  constexpr uint32_t longest_scan_ms = 10 * 1000;
  // Before that time the subtraction wraps to a large number
  return since_connected + longest_scan_ms - ap_timeout <= 2 * longest_scan_ms;
}

/// This component is responsible for managing the ESP WiFi interface.
class WiFiComponent final : public Component {
 public:
  /// Construct a WiFiComponent.
  WiFiComponent();

  void set_sta(const WiFiAP &ap);
  // Returns a copy of the currently selected AP configuration
  WiFiAP get_sta() const;
  // add_sta kept out of line: inlining it into the generated setup() grows flash
  void add_sta(const WiFiAP &ap);
  void clear_sta();
  using NetworkList = StaticVector<WiFiAP, WIFI_NETWORK_COUNT>;
  const NetworkList &get_networks() const { return this->sta_; }
  /// Replaces all networks, without saving them
  void set_networks(const NetworkList &networks);
  /// Starts a wifi.configure and returns a copy of the networks to go back to; null when out of memory or while
  /// another one runs, since each replaces the networks. end_configure() ends it.
  RAMUniquePtr<NetworkList> begin_configure();
  void end_configure() { this->configuring_ = false; }

#ifdef USE_WIFI_AP
  /** Setup an Access Point that should be created if no connection to a station can be made.
   *
   * This can also be used without set_sta(). Then the AP will always be active.
   *
   * If both STA and AP are defined, then both will be enabled at startup, but if a connection to a station
   * can be made, the AP will be turned off again.
   */
  void set_ap(const WiFiAP &ap);
  WiFiAP get_ap() { return this->ap_; }
  void set_ap_timeout(uint32_t ap_timeout) { ap_timeout_ = ap_timeout; }
#endif  // USE_WIFI_AP

#ifdef USE_WIFI_DPP
  // Code generation passes string literals that live in flash
  void set_dpp_key(const char *key) { this->dpp_key_ = key; }
  void set_dpp_device_info(const char *info) { this->dpp_device_info_ = info; }
  void set_dpp_channels(const char *channels) { this->dpp_channels_ = channels; }
  void set_dpp_timeout(uint32_t timeout) { this->dpp_timeout_ = timeout; }
#ifdef USE_WIFI_DPP_URI_TRIGGER
  template<typename F> void add_on_dpp_uri_callback(F &&callback) {
    this->dpp_uri_callback_.add(std::forward<F>(callback));
  }
#endif
  /// The Easy Connect URI to show as a QR code, nullptr until the supplicant has generated it
  const char *get_dpp_uri() const { return this->dpp_uri_.get(); }
#endif

  void enable();
  void disable();
  bool is_disabled() { return this->state_ == WIFI_COMPONENT_STATE_DISABLED; }
  void start_scanning();
  void check_scanning_finished(uint32_t now);
  void start_connecting(const WiFiAP &ap);
  // Backward compatibility overload - ignores 'two' parameter
  void start_connecting(const WiFiAP &ap, bool /* two */) { this->start_connecting(ap); }

  void check_connecting_finished(uint32_t now);

  void retry_connect();
  /// Connection attempts started since set_sta() last replaced the networks
  uint8_t get_connect_attempts() const { return this->connect_attempts_; }

  void set_reboot_timeout(uint32_t reboot_timeout) { this->reboot_timeout_ = reboot_timeout; }

  bool is_connected() const { return this->connected_; }

  /// True while a post-connect roaming scan holds the radio off-channel.
  bool is_roaming_scan_active() const { return this->roaming_state_ == RoamingState::SCANNING; }

  /// True while a post-connect roam is in progress (scanning off-channel, reassociating,
  /// or recovering from a failed roam).
  bool is_roaming() const { return this->roaming_state_ != RoamingState::IDLE; }

#ifdef USE_ESP32
  /// esp_netif handle of the station interface, used by network for default-route
  /// arbitration. nullptr until wifi_lazy_init_() has run.
  esp_netif_t *get_esp_netif_sta();
#endif

  void set_power_save_mode(WiFiPowerSaveMode power_save);
  void set_min_auth_mode(WifiMinAuthMode min_auth_mode) { min_auth_mode_ = min_auth_mode; }
  void set_output_power(float output_power) { output_power_ = output_power; }
#if defined(USE_ESP32) && defined(SOC_WIFI_SUPPORT_5G)
  void set_band_mode(wifi_band_mode_t band_mode);
  wifi_band_mode_t get_band_mode() const { return this->band_mode_; }
#endif
#ifdef USE_WIFI_BAND_MODE_SELECT
  SUB_SELECT(band_mode)
#endif
#ifdef USE_WIFI_PHY_MODE
  void set_phy_mode(WiFi8266PhyMode phy_mode) { this->phy_mode_ = phy_mode; }
#endif

  void set_passive_scan(bool passive) { this->passive_scan_ = passive; }

  void save_wifi_sta(const std::string &ssid, const std::string &password);
  void save_wifi_sta(const char *ssid, const char *password);
  /// Saves the network for the next boot, without setting it now
  void store_wifi_sta(const char *ssid, const char *password);
  void save_wifi_sta(StringRef ssid, StringRef password) { this->save_wifi_sta(ssid.c_str(), password.c_str()); }

  // ========== INTERNAL METHODS ==========
  // (In most use cases you won't need these)
  /// Setup WiFi interface.
  void setup() override;
#if defined(USE_ESP32) || defined(USE_LN882X) || defined(USE_BK72XX)
  void on_powerdown() override;
#endif
  void start();
  void dump_config() override;
  void restart_adapter();
  /// WIFI setup_priority.
  float get_setup_priority() const override { return setup_priority::WIFI; }
  /// Reconnect WiFi if required.
  void loop() override;

  bool has_sta() const { return !this->sta_.empty(); }
  bool has_ap() const { return this->has_ap_; }
  bool is_ap_active() const { return this->ap_started_; }

#ifdef USE_WIFI_11KV_SUPPORT
  void set_btm(bool btm) { this->btm_ = btm; }
  void set_rrm(bool rrm) { this->rrm_ = rrm; }
#endif

  network::IPAddress get_dns_address(int num);
  network::IPAddresses get_ip_addresses();
  /// Returns nullptr when no explicit use_address is configured and the address is
  /// derived at runtime from the device name (see network::get_use_address_to()).
  const char *get_use_address() const { return this->use_address_; }
  void set_use_address(const char *use_address) { this->use_address_ = use_address; }

  /// Main-loop callers may read this directly. Callers on any other task must
  /// hold a ScanResultsLock for the whole iteration and must call
  /// wifi.request_wifi_scan_results_lock() from their code generation.
  const wifi_scan_vector_t<WiFiScanResult> &get_scan_result() const { return scan_result_; }
  /// Whether the driver limited the last scan to one network, so its results may lack the others.
  bool is_scan_filtered() const { return this->is_scan_driver_filtered_(); }
  /// Whether a scan is running. With a stored network this is the scan to connect, including a wait for the driver
  /// to accept it. Without one only a scan another component started can run, and it counts while the driver runs
  /// it, up to the scan timeout.
  bool is_scanning() const;
  /// Improv BLE started: the retry cycle scans once for its network list, as it does when the portal opens.
  void request_provisioning_scan() { this->provisioning_needs_scan_ = true; }

  network::IPAddress wifi_soft_ap_ip();

  bool has_sta_priority(const bssid_t &bssid) {
    for (auto &it : this->sta_priorities_) {
      if (it.bssid == bssid)
        return true;
    }
    return false;
  }
  int8_t get_sta_priority(const bssid_t bssid) {
    for (auto &it : this->sta_priorities_) {
      if (it.bssid == bssid)
        return it.priority;
    }
    return 0;
  }
  void set_sta_priority(bssid_t bssid, int8_t priority);

  network::IPAddresses wifi_sta_ip_addresses();
  /// Write SSID to buffer without heap allocation.
  /// Returns pointer to buffer, or empty string if not connected.
  const char *wifi_ssid_to(std::span<char, SSID_BUFFER_SIZE> buffer);
  bssid_t wifi_bssid();

  int8_t wifi_rssi();

  void set_enable_on_boot(bool enable_on_boot) { this->enable_on_boot_ = enable_on_boot; }
#ifdef USE_WIFI_LEASE_CACHE
  void set_lease_cache_max_age(uint32_t seconds) { this->lease_cache_max_age_ = seconds; }
#endif
  /// Store every network a scan finds; the results are still freed on connect.
  void set_full_scan_results(bool full_scan_results) { this->full_scan_results_ = full_scan_results; }
  /// As set_full_scan_results(), and keep the results after connecting.
  void set_keep_scan_results(bool keep_scan_results) { this->keep_scan_results_ = keep_scan_results; }
  void set_post_connect_roaming(bool enabled) { this->post_connect_roaming_ = enabled; }

  /** Force an immediate post-connect roaming check, bypassing the periodic interval and the
   * per-connection attempt limit. Does nothing (besides a debug log) if not connected, if a
   * roam scan or connect is already in progress, or if roaming is currently suppressed.
   */
  void force_roam_check();

#ifdef USE_WIFI_NETWORK_LIST_SCAN
  /// Scan for every network in range while staying connected. Returns true while such a scan is wanted or
  /// running, false when none can start now.
  bool start_network_list_scan();
  /// Whether that scan has ended; read get_scan_result(), then call end_network_list_scan() to free it.
  bool is_network_list_ready() const { return this->network_list_scan_ && !this->is_roaming_scan_active(); }
  void end_network_list_scan();
#endif

#ifdef USE_WIFI_CONNECT_TRIGGER
  void set_on_connect(void (*callback)()) { this->on_connect_ = callback; }
#endif
#ifdef USE_WIFI_DISCONNECT_TRIGGER
  void set_on_disconnect(void (*callback)()) { this->on_disconnect_ = callback; }
#endif
#ifdef USE_WIFI_AP_START_TRIGGER
  void set_on_ap_start(void (*callback)()) { this->on_ap_start_ = callback; }
#endif
#ifdef USE_WIFI_AP_STOP_TRIGGER
  void set_on_ap_stop(void (*callback)()) { this->on_ap_stop_ = callback; }
#endif

  int32_t get_wifi_channel();

#ifdef USE_WIFI_IP_STATE_LISTENERS
  /** Add a callback for IP state changes; needs wifi.request_ip_state_listener() in to_code.
   * Receives: IP addresses, DNS address 1, DNS address 2
   */
  template<typename F> void add_ip_state_callback(F &&cb) { this->ip_state_callbacks_.add(std::forward<F>(cb)); }
  ESPDEPRECATED("Pass bind_method<&MyClass::handler>(this) to add_ip_state_callback() instead. Removed in 2027.7.0.",
                "2027.1.0")
  void add_ip_state_listener(WiFiIPStateListener *listener) {
    this->add_ip_state_callback(bind_method<&WiFiIPStateListener::on_ip_state>(listener));
  }
#endif  // USE_WIFI_IP_STATE_LISTENERS
#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
  /// Add a callback for scan results; needs wifi.request_scan_results_listener() in to_code.
  template<typename F> void add_scan_results_callback(F &&cb) {
    this->scan_results_callbacks_.add(std::forward<F>(cb));
  }
  ESPDEPRECATED(
      "Pass bind_method<&MyClass::handler>(this) to add_scan_results_callback() instead. Removed in 2027.7.0.",
      "2027.1.0")
  void add_scan_results_listener(WiFiScanResultsListener *listener) {
    this->add_scan_results_callback(bind_method<&WiFiScanResultsListener::on_wifi_scan_results>(listener));
  }
#endif  // USE_WIFI_SCAN_RESULTS_LISTENERS
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
  /** Add a callback for connection state changes; needs wifi.request_connect_state_listener() in to_code.
   * Receives: SSID, BSSID (empty SSID on disconnect)
   */
  template<typename F> void add_connect_state_callback(F &&cb) {
    this->connect_state_callbacks_.add(std::forward<F>(cb));
  }
  ESPDEPRECATED(
      "Pass bind_method<&MyClass::handler>(this) to add_connect_state_callback() instead. Removed in 2027.7.0.",
      "2027.1.0")
  void add_connect_state_listener(WiFiConnectStateListener *listener) {
    this->add_connect_state_callback(bind_method<&WiFiConnectStateListener::on_wifi_connect_state>(listener));
  }
#endif  // USE_WIFI_CONNECT_STATE_LISTENERS
#ifdef USE_WIFI_POWER_SAVE_LISTENERS
  /// Add a callback for power save mode changes; needs wifi.request_power_save_listener() in to_code.
  template<typename F> void add_power_save_callback(F &&cb) { this->power_save_callbacks_.add(std::forward<F>(cb)); }
  ESPDEPRECATED("Pass bind_method<&MyClass::handler>(this) to add_power_save_callback() instead. Removed in 2027.7.0.",
                "2027.1.0")
  void add_power_save_listener(WiFiPowerSaveListener *listener) {
    this->add_power_save_callback(bind_method<&WiFiPowerSaveListener::on_wifi_power_save>(listener));
  }
#endif  // USE_WIFI_POWER_SAVE_LISTENERS
#ifdef USE_WIFI_AP_START_LISTENERS
  /// Add a callback run from loop() once the AP is up; needs wifi.request_ap_start_listener() in to_code.
  template<typename F> void add_ap_start_callback(F &&cb) { this->ap_start_callbacks_.add(std::forward<F>(cb)); }
#endif  // USE_WIFI_AP_START_LISTENERS

#ifdef USE_WIFI_RUNTIME_POWER_SAVE
  /** Request high-performance mode (no power saving) for improved WiFi latency.
   *
   * Components that need maximum WiFi performance (e.g., audio streaming, large data transfers)
   * can call this method to temporarily disable WiFi power saving. Multiple components can
   * request high performance simultaneously using a counting semaphore.
   *
   * Power saving will be restored to the YAML-configured mode when all components have
   * called release_high_performance().
   *
   * Note: Only supported on ESP32.
   *
   * @return true if request was satisfied (high-performance mode active or already configured),
   *         false if operation failed (semaphore error)
   */
  bool request_high_performance();

  /** Release a high-performance mode request.
   *
   * Should be called when a component no longer needs maximum WiFi latency.
   * When all requests are released (semaphore count reaches zero), WiFi power saving
   * is restored to the YAML-configured mode.
   *
   * Note: Only supported on ESP32.
   *
   * @return true if release was successful (or already in high-performance config),
   *         false if operation failed (semaphore error)
   */
  bool release_high_performance();
#endif  // USE_WIFI_RUNTIME_POWER_SAVE

#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_ROAMING_SUPPRESSION)
  /** Add or release one request to suppress post-connect roaming scans.
   *
   * Components that are disrupted by the radio briefly going off-channel during a
   * scan (e.g., audio playback) can pass true to pause periodic roaming scans while
   * active, and false once they are done. Multiple components can hold a request at
   * the same time; roaming resumes once every request has been released.
   *
   * A roaming scan already in progress is allowed to finish; this only prevents new
   * roaming scans from starting. The roaming interval timer is not reset, so roaming
   * resumes on the next loop once suppression is released (and the interval elapsed).
   *
   * The count saturates instead of wrapping, and a release with no outstanding request
   * is ignored, so an unmatched call can never leave roaming suppressed for good.
   *
   * Note: Only supported on ESP32.
   *
   * Thread-safe: may be called from any task.
   */
  void set_roaming_suppressed(bool suppressed) {
    uint8_t current = this->roaming_suppression_count_.load(std::memory_order_relaxed);
    if (suppressed) {
      while (current < std::numeric_limits<uint8_t>::max() &&
             !this->roaming_suppression_count_.compare_exchange_weak(current, current + 1, std::memory_order_relaxed)) {
      }
    } else {
      while (current > 0 &&
             !this->roaming_suppression_count_.compare_exchange_weak(current, current - 1, std::memory_order_relaxed)) {
      }
    }
  }

  /// Same as set_roaming_suppressed(true).
  void request_roaming_suppression() { this->set_roaming_suppressed(true); }

  /// Same as set_roaming_suppressed(false); must be paired with a prior request.
  void release_roaming_suppression() { this->set_roaming_suppressed(false); }
#endif  // USE_ESP32 && USE_WIFI_RUNTIME_ROAMING_SUPPRESSION

 protected:
#ifdef USE_WIFI_AP
  void setup_ap_config_();
  /// End the portals and turn the AP off.
  void disable_ap_();
  /// End the portals and forget the AP's state, before the radio takes the AP down.
  void forget_ap_();
#ifdef USE_WIFI_AP_EXCLUSIVE
  /// Drop the fallback AP so the networks can be tried; it comes back after ap_timeout.
  void pause_exclusive_ap_();
#endif
#endif  // USE_WIFI_AP

#ifdef USE_WIFI_AP_WISP
  /// Whether there is an IPv4 resolver to offer AP clients: a configured one, or the station's
  bool ap_dns_known_();
  /// Hand the AP DHCP server its resolvers; false when one could not be set
  bool write_ap_dns_();
#ifndef USE_WIFI_AP_WISP_STATIC_DNS
  /// Pass the station's resolvers on to AP clients when they changed
  void apply_ap_dns_();
#ifdef USE_WIFI_AP_WISP_PORTAL
  /// Disconnect the AP clients so they rejoin with the resolver now offered; a few retries, then the AP restarts
  void drop_ap_clients_(uint8_t attempt = 0);
  /// DHCP offers the AP's own address while the portal is up for a station that is down, or while the
  /// upstream has no resolver, so lookups reach the portal
  bool offer_own_dns_();
#endif
#endif
#endif

  void print_connect_params_();
  WiFiAP build_params_for_current_phase_();

  /// Determine next retry phase based on current state and failure conditions
  WiFiRetryPhase determine_next_phase_();
  /// Transition to a new retry phase with logging
  /// Returns true if a scan was started (caller should wait), false otherwise
  bool transition_to_phase_(WiFiRetryPhase new_phase);
  /// Check if we need valid scan results for the current phase but don't have any
  /// Returns true if the phase requires scan results but they're missing or don't match
  bool needs_scan_results_() const;
  /// Check if we went through EXPLICIT_HIDDEN phase (first network is marked hidden)
  /// Used in RETRY_HIDDEN to determine whether to skip explicitly hidden networks
  bool went_through_explicit_hidden_phase_() const;
  /// Find the index of the first non-hidden network
  /// Returns where EXPLICIT_HIDDEN phase would have stopped, or -1 if all networks are hidden
  int8_t find_first_non_hidden_index_() const;
  /// Check if an SSID was seen in the most recent scan results
  /// Used to skip hidden mode for SSIDs we know are visible
  bool ssid_was_seen_in_scan_(const CompactString &ssid) const;
  /// Check if full scan results are needed (captive portal active, improv, listeners)
  bool needs_full_scan_results_() const;
  /// The configured network a scan result belongs to, or nullptr (for scan result filtering)
  /// Matches by SSID when configured, or by BSSID for BSSID-only configs
  const WiFiAP *find_configured_network_(const char *ssid, const uint8_t *bssid) const;
  bool matches_configured_network_(const char *ssid, const uint8_t *bssid) const {
    return this->find_configured_network_(ssid, bssid) != nullptr;
  }
  /// Log a discarded scan result at VERBOSE level (skipped during roaming scans to avoid log overflow)
  void log_discarded_scan_result_(const char *ssid, const uint8_t *bssid, int8_t rssi, uint8_t channel);
  /// Find next SSID that wasn't in scan results (might be hidden)
  /// Returns index of next potentially hidden SSID, or -1 if none found
  /// @param start_index Start searching from index after this (-1 to start from beginning)
  int8_t find_next_hidden_sta_(int8_t start_index);
  /// Log failed connection and decrease BSSID priority to avoid repeated attempts
  void log_and_adjust_priority_for_failed_connect_();
  /// Clear all BSSID priority penalties after successful connection (stale after disconnect)
  void clear_all_bssid_priorities_();
  /// Advance to next target (AP/SSID) within current phase, or increment retry counter
  /// Called when staying in the same phase after a failed connection attempt
  void advance_to_next_target_or_increment_retry_();
  /// Start initial connection - either scan or connect directly to hidden networks
  void start_initial_connection_();
  const WiFiAP *get_selected_sta_() const {
    if (this->selected_sta_index_ >= 0 && static_cast<size_t>(this->selected_sta_index_) < this->sta_.size()) {
      return &this->sta_[this->selected_sta_index_];
    }
    return nullptr;
  }

  void reset_selected_ap_to_first_if_invalid_() {
    if (this->selected_sta_index_ < 0 || static_cast<size_t>(this->selected_sta_index_) >= this->sta_.size()) {
      this->selected_sta_index_ = this->sta_.empty() ? -1 : 0;
    }
  }

  bool all_networks_hidden_() const {
    return !this->sta_.empty() &&
           std::all_of(this->sta_.begin(), this->sta_.end(), [](const WiFiAP &ap) { return ap.get_hidden(); });
  }

  bool wifi_loop_();
#ifdef USE_ESP8266
  void process_pending_callbacks_();
#endif
  bool wifi_mode_(optional<bool> sta, optional<bool> ap);
  bool wifi_sta_pre_setup_();
  bool wifi_apply_output_power_(float output_power);
  bool wifi_apply_power_save_();
  /// Output power and power save, wherever the radio first comes up: start() with networks, the AP without.
  void apply_radio_settings_();
#if defined(USE_ESP32) && defined(SOC_WIFI_SUPPORT_5G)
  bool wifi_apply_band_mode_();
#endif
#ifdef USE_WIFI_PHY_MODE
  bool wifi_apply_phy_mode_();
#endif
  bool wifi_sta_ip_config_(const optional<ManualIP> &manual_ip);
  bool wifi_apply_hostname_();
  bool wifi_sta_connect_(const WiFiAP &ap);
  void wifi_pre_setup_();
#ifdef USE_ESP32
  // ESP-IDF only: defers esp_wifi_init() + netif creation (which allocate ~15-30KB of
  // DMA-capable internal SRAM) until wifi actually needs to come up. Idempotent.
  // Called from setup() only when enable_on_boot_=true, and from enable() on first use.
  void wifi_lazy_init_();
#endif
  WiFiSTAConnectStatus wifi_sta_connect_status_() const;
  bool is_connected_() const {
    return this->state_ == WIFI_COMPONENT_STATE_STA_CONNECTED &&
           this->wifi_sta_connect_status_() == WiFiSTAConnectStatus::CONNECTED && !this->error_from_callback_;
  }
  void update_connected_state_() { this->connected_ = this->is_connected_(); }
  bool wifi_scan_start_(bool passive);

#ifdef USE_WIFI_AP
  bool wifi_ap_ip_config_(const optional<ManualIP> &manual_ip);
  bool wifi_start_ap_(const WiFiAP &ap);
#endif  // USE_WIFI_AP

  bool wifi_disconnect_();

  network::IPAddress wifi_subnet_mask_();
  network::IPAddress wifi_gateway_ip_();
  network::IPAddress wifi_dns_ip_(int num);

#ifdef USE_WIFI_DPP
  // Starts listening for a DPP configurator; the platform half reports whether the driver accepted
  void start_dpp_listen_(uint32_t now);
  void stop_dpp_listen_();
#endif
  /// Wait before the next attempt; while a configurator is waited for, the wait is its listen window
  void start_cooldown_();
#ifdef USE_WIFI_DPP
  void wifi_dpp_init_();
  bool wifi_dpp_start_listen_();
  void wifi_dpp_stop_listen_();
#endif
  bool is_dpp_active_();
  /// A portal, improv or DPP is waiting for credentials, so the retry machine must not disturb the radio
  bool is_provisioning_active_();
  /// An OTA upload may be running over the AP
  bool ota_hold_() const {
#if defined(USE_WIFI_AP) && defined(USE_OTA)
    return this->ap_setup_ && ota::UpdateLock::any_held();
#else
    return false;
#endif
  }
  /// The provisioning window has closed, so no new provisioning surface may start
  bool is_provisioning_closed_();
  bool is_captive_portal_active_();
  /// captive_portal or the web_server AP mode is serving a user on the access point
  bool is_ap_portal_active_();
  void start_ap_portal_();
  void end_ap_portal_();
#ifdef USE_WIFI_AP
  /// Scan alongside the AP so the portal can list networks, when there is no station to try
  void start_portal_scan_();
#endif
  bool is_improv_ble_active_();
  /// captive_portal or Improv BLE lists the networks found, so it needs a scan after it starts
  bool is_network_list_provisioning_active_() {
    return this->is_captive_portal_active_() || this->is_improv_ble_active_();
  }

#ifdef USE_WIFI_FAST_CONNECT
  bool load_fast_connect_settings_(WiFiAP &params);
  void save_fast_connect_settings_(const bssid_t &bssid, uint8_t channel);
#endif

#ifdef USE_WIFI_LEASE_CACHE
  void load_lease_settings_();
  void save_lease_settings_();
  void clear_lease_settings_();
  // Cached lease belongs to the selected network and is still provably valid.
  bool lease_valid_for_apply_() const;
  void renew_cached_lease_();
#endif

  // Post-connect roaming methods
  void check_roaming_(uint32_t now);
  void process_roaming_scan_();
  /// Start a scan without leaving the network; the roaming state is SCANNING until it ends.
  bool start_connected_scan_();
  void clear_roaming_state_();
#ifdef USE_ESP32
  /// Redo post-connect bookkeeping after a driver-initiated roam (e.g. 802.11v BTM)
  /// @param bssid The new AP's BSSID, taken from the connected event
  /// @param channel The new AP's channel, taken from the connected event
  void handle_driver_roam_(const bssid_t &bssid, uint8_t channel);
#endif

  /// Returns true if a component has requested that roaming scans be suppressed (e.g. during audio playback).
  bool roaming_suppressed_() const {
#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_ROAMING_SUPPRESSION)
    return this->roaming_suppression_count_.load(std::memory_order_relaxed) != 0;
#else
    return false;
#endif
  }

  /// Free scan results memory unless a component needs them
  void release_scan_results_();

#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
  /// Notify connect state listeners (called after state machine reaches STA_CONNECTED)
  void notify_connect_state_listeners_();
  /// Notify connect state listeners of disconnection
  void notify_disconnect_state_listeners_();
#endif
#ifdef USE_WIFI_IP_STATE_LISTENERS
  /// Notify IP state listeners with current addresses
  void notify_ip_state_listeners_();
#endif
#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
  /// Notify scan results listeners with current scan results
  void notify_scan_results_listeners_();
#endif

#ifdef USE_ESP8266
  static void wifi_event_callback(System_Event_t *event);
  void wifi_scan_done_callback_(void *arg, STATUS status);
  static void s_wifi_scan_done_callback(void *arg, STATUS status);
#endif

#ifdef USE_ESP32
  void wifi_process_event_(IDFWiFiEvent *data);
  void clear_sta_session_();
  friend void event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data);
#endif

  friend class ScanResultsLock;

#ifdef USE_RP2
  static int s_wifi_scan_result(void *env, const cyw43_ev_scan_result_t *result);
  void wifi_scan_result_(void *env, const cyw43_ev_scan_result_t *result);
#ifdef USE_WIFI_AP
  // NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
  friend void ::__wrap_cyw43_cb_process_async_event(void *cb_data, const cyw43_async_event_t *ev);
  // NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
#endif
#endif

#ifdef USE_LIBRETINY
  void wifi_event_callback_(arduino_event_id_t event, arduino_event_info_t info);
  void wifi_process_event_(LTWiFiEvent *event);
  void wifi_scan_done_callback_();
#endif

  // Large/pointer-aligned members first
  std::vector<WiFiSTAPriority> sta_priorities_;
  // Guarded by ScanResultsLock (see below this class)
  wifi_scan_vector_t<WiFiScanResult> scan_result_;
#ifdef WIFI_SCAN_RESULTS_LOCK_ENABLED
  Mutex scan_result_lock_;
#endif
#ifdef USE_WIFI_IP_STATE_LISTENERS
  StaticCallbackManager<ESPHOME_WIFI_IP_STATE_LISTENERS,
                        void(const network::IPAddresses &, const network::IPAddress &, const network::IPAddress &)>
      ip_state_callbacks_;
#endif
#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
  StaticCallbackManager<ESPHOME_WIFI_SCAN_RESULTS_LISTENERS, void(const wifi_scan_vector_t<WiFiScanResult> &)>
      scan_results_callbacks_;
#endif
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
  StaticCallbackManager<ESPHOME_WIFI_CONNECT_STATE_LISTENERS, void(StringRef, std::span<const uint8_t, 6>)>
      connect_state_callbacks_;
#endif
#ifdef USE_WIFI_POWER_SAVE_LISTENERS
  StaticCallbackManager<ESPHOME_WIFI_POWER_SAVE_LISTENERS, void(WiFiPowerSaveMode)> power_save_callbacks_;
#endif
#ifdef USE_WIFI_AP_START_LISTENERS
  StaticCallbackManager<ESPHOME_WIFI_AP_START_LISTENERS, void()> ap_start_callbacks_;
#endif
  ESPPreferenceObject pref_;
#ifdef USE_WIFI_FAST_CONNECT
  ESPPreferenceObject fast_connect_pref_;
#endif
#ifdef USE_WIFI_LEASE_CACHE
  ESPPreferenceObject lease_cache_pref_;
  SavedWifiLeaseSettings cached_lease_{};  // version 0 = none
  // Current IP came from the cache (DHCP not run); suppresses saving until a real lease arrives.
  bool applied_cached_lease_{false};
  uint32_t lease_cache_max_age_{0};  // 0 = no cap
#endif
#ifdef USE_WIFI_CONNECT_TRIGGER
  void (*on_connect_)(){nullptr};
#endif
#ifdef USE_WIFI_DISCONNECT_TRIGGER
  void (*on_disconnect_)(){nullptr};
#endif
#ifdef USE_WIFI_AP_START_TRIGGER
  void (*on_ap_start_)(){nullptr};
#endif
#ifdef USE_WIFI_AP_STOP_TRIGGER
  void (*on_ap_stop_)(){nullptr};
#endif
#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
  SemaphoreHandle_t high_performance_semaphore_{nullptr};
#endif

  static constexpr uint8_t FIRST_5GHZ_CHANNEL = 36;

  // Post-connect roaming constants
  static constexpr uint32_t ROAMING_CHECK_INTERVAL = 5 * 60 * 1000;  // 5 minutes
  static constexpr int8_t ROAMING_MIN_IMPROVEMENT = 10;              // dB
  static constexpr int8_t ROAMING_GOOD_RSSI = -49;                   // Skip scan if signal is excellent
  static constexpr uint8_t ROAMING_MAX_ATTEMPTS = 3;
  // Grace period after roaming scan completes. If WiFi disconnects within this
  // window (e.g., ESP8266 Beacon Timeout caused by going off-channel during scan),
  // the disconnect is treated as roaming-related and the attempts counter is preserved.
  static constexpr uint32_t ROAMING_SCAN_GRACE_PERIOD = 30 * 1000;  // 30 seconds

  void set_last_connected_(uint32_t now) {
    this->last_connected_ = now;
#if defined(USE_WIFI_AP) && !defined(USE_WIFI_AP_EXCLUSIVE)
    this->ap_start_failures_ = 0;
#endif
  }

  // 4-byte members
  float output_power_{NAN};
  uint32_t action_started_;
  uint32_t last_connected_{0};
#if defined(USE_WIFI_AP_EXCLUSIVE) || defined(USE_WIFI_AP_PERSISTENT)
  uint32_t ap_changed_{0};  // When the AP was last started or paused
#endif
  uint32_t reboot_timeout_{900000};  // Keep in sync with DEFAULT_REBOOT_TIMEOUT in __init__.py
  uint32_t roaming_last_check_{0};
  uint32_t roaming_scan_end_{0};  // Timestamp when last roaming scan completed
#ifdef USE_WIFI_AP
  uint32_t ap_timeout_{90000};  // Keep in sync with DEFAULT_AP_TIMEOUT in __init__.py
  // WiFiAP is byte aligned unless EAP is enabled; placed before the
  // 1-byte members so they pack into its trailing bytes instead of padding after it
  WiFiAP ap_;
#endif  // USE_WIFI_AP
#ifdef USE_WIFI_DPP
  const char *dpp_key_{nullptr};
  const char *dpp_device_info_{nullptr};
  const char *dpp_channels_{nullptr};
  std::unique_ptr<char[]> dpp_uri_;  // written by the event task before the URI event is queued
#ifdef USE_WIFI_DPP_URI_TRIGGER
  CallbackManager<void(const char *)> dpp_uri_callback_;
#endif
  uint32_t dpp_timeout_{60000};  // Keep in sync with DEFAULT_DPP_TIMEOUT in __init__.py
  uint32_t dpp_listen_started_{0};
#endif

  // 1-byte enums and integers
  WiFiComponentState state_{WIFI_COMPONENT_STATE_OFF};
  WiFiPowerSaveMode power_save_{WIFI_POWER_SAVE_NONE};
#if defined(USE_ESP32) && defined(SOC_WIFI_SUPPORT_5G)
  wifi_band_mode_t band_mode_{WIFI_BAND_MODE_AUTO};
#endif
#ifdef USE_WIFI_PHY_MODE
  WiFi8266PhyMode phy_mode_{WIFI_8266_PHY_MODE_AUTO};
#endif
  WifiMinAuthMode min_auth_mode_{WIFI_MIN_AUTH_MODE_WPA2};
  WiFiRetryPhase retry_phase_{WiFiRetryPhase::INITIAL_CONNECT};
  uint8_t num_retried_{0};
  uint8_t connect_attempts_{0};
  // Index into sta_ array for the currently selected AP configuration (-1 = none selected)
  // Used to access password, manual_ip, priority, EAP settings, and hidden flag
  // int8_t limits to 127 APs (enforced in __init__.py via MAX_WIFI_NETWORKS)
  int8_t selected_sta_index_{-1};
  uint8_t roaming_attempts_{0};
  // While the driver refuses the scan: the interval since action_started_ of the next ask, else 0
  uint8_t scan_retry_slot_{0};
#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_ROAMING_SUPPRESSION)
  // Count of active roaming-suppression requests. Incremented/decremented from any task
  // (e.g. audio playback), read in loop(). Roaming scans are paused while non-zero.
  // Relaxed ordering is sufficient: the count value is the only data shared across threads,
  // so no happens-before relationship with other memory needs to be established.
  std::atomic<uint8_t> roaming_suppression_count_{0};
#endif
#if USE_NETWORK_IPV6 && (USE_NETWORK_MIN_IPV6_ADDR_COUNT > 0)
  uint8_t num_ipv6_addresses_{0};
#endif
  bool error_from_callback_{false};
#if defined(USE_RP2) || defined(USE_LIBRETINY)
  constexpr bool is_scan_driver_filtered_() const { return false; }
#else
  /// Whether the driver filtered the last scan it accepted.
  bool is_scan_driver_filtered_() const { return this->scan_driver_filtered_; }
#endif
  /// SSID the driver filters the next scan by, or nullptr for a full scan. Only ESP32 and ESP8266 call it.
  const char *scan_driver_filter_() const;
#if defined(USE_ESP8266) || defined(USE_LIBRETINY)
  // Platform-specific STA state enum, defined in platform cpp file.
  // On ESP8266, written from SDK system context (wifi_event_callback) —
  // uint8_t writes are atomic on Xtensa LX106 so no synchronization is needed.
  uint8_t sta_state_{0};
#endif
#ifdef USE_LIBRETINY
  // First attempt since STA-up (re-armed on every STA off->on); the
  // pre-attempt teardown is skipped then.
  bool lt_first_connect_attempt_{true};
  // A self-inflicted disconnect from that teardown is pending; it must not
  // consume an ignored-disconnect slot.
  bool lt_teardown_event_pending_{false};
#endif
  RetryHiddenMode retry_hidden_mode_{RetryHiddenMode::BLIND_RETRY};
  RoamingState roaming_state_{RoamingState::IDLE};
  bssid_t roaming_target_bssid_{};  // BSSID of the AP we're trying to roam to
#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
  WiFiPowerSaveMode configured_power_save_{WIFI_POWER_SAVE_NONE};
#endif

  // Bools and bitfields
  // Pending listener callbacks deferred from platform callbacks to main loop.
  // Empty when no listener needs deferring (e.g. ESP32 without connect state listeners)
  [[no_unique_address]] struct {
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
    // Deferred until state machine reaches STA_CONNECTED so wifi.connected
    // condition returns true in listener automations.
    bool connect_state : 1;
#ifdef USE_ESP8266
    // ESP8266: also defer disconnect notification to main loop
    bool disconnect : 1;
#endif
#endif
#if defined(USE_ESP8266) && defined(USE_WIFI_IP_STATE_LISTENERS)
    bool got_ip : 1;
#endif
#if defined(USE_ESP8266) && defined(USE_WIFI_SCAN_RESULTS_LISTENERS)
    bool scan_complete : 1;
#endif
  } pending_{};
  bool has_ap_{false};
#if defined(USE_WIFI_CONNECT_TRIGGER) || defined(USE_WIFI_DISCONNECT_TRIGGER)
  bool handled_connected_state_{false};
#endif
#if defined(USE_WIFI_AP_START_TRIGGER) || defined(USE_WIFI_AP_STOP_TRIGGER) || defined(USE_WIFI_AP_START_LISTENERS)
  bool handled_ap_state_{false};
#endif
  bool scan_done_{false};
  bool ap_setup_{false};
  bool ap_started_{false};
#ifdef USE_WIFI_DPP
  bool dpp_listening_{false};
#endif
#ifdef USE_WIFI_AP
  // Stations joined to the AP; they hold the reboot timeout and keep an exclusive AP from pausing.
  // Counted on the main loop on ESP32 and LibreTiny (queued events), in the SDK callback on ESP8266 and
  // in the driver's interrupt context on the Pico W. The main loop only reads the byte while the AP is up
  // and only writes it (a reset) while the AP is down, so no lock is needed.
  uint8_t ap_clients_{0};
#ifndef USE_WIFI_AP_EXCLUSIVE
  // Fallback AP starts that failed since the last connection; each one waits another ap_timeout
  uint8_t ap_start_failures_{0};
#endif
#endif
#ifdef USE_WIFI_AP_WISP_PORTAL
  // DHCP offers the AP's own address; apply_ap_dns_() drops the clients whenever that changes
  bool ap_offers_own_dns_{false};
#endif
  // Share a byte, both are only used on the main loop
  bool passive_scan_ : 1 {false};
  bool scan_driver_filtered_ : 1 {false};
  bool has_saved_wifi_settings_{false};
  bool configuring_{false};
#ifdef USE_WIFI_11KV_SUPPORT
  bool btm_{false};
  bool rrm_{false};
#endif
  bool enable_on_boot_{true};
#ifdef USE_ESP32
  // Tracks whether esp_wifi_init() + netif creation has happened. Allows enable()
  // to be called at runtime without re-allocating, and ensures the heavy init is
  // skipped entirely when enable_on_boot_ is false until first enable().
  bool wifi_initialized_{false};
#endif
  bool got_ipv4_address_{false};
  bool full_scan_results_ : 1 {false};
  bool keep_scan_results_ : 1 {false};
#ifdef USE_WIFI_NETWORK_LIST_SCAN
  bool network_list_scan_{false};
#endif
  // No scan has started, or ended with results, since the portal opened or Improv BLE started
  bool provisioning_needs_scan_{false};
  bool skip_cooldown_next_cycle_{false};
  bool connected_{false};
  bool post_connect_roaming_{true};  // Enabled by default
#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
  bool is_high_performance_mode_{false};
#endif

#ifdef USE_ESP32
  // Lock-free SPSC queue for WiFi events from ESP-IDF event handler.
  // 17 slots = 16 usable (ring buffer reserves one slot). WiFi events are rare.
  // Placed at end of class to avoid padding between smaller fields.
  LockFreeQueue<IDFWiFiEvent, 17> event_queue_;
#endif

#ifdef USE_LIBRETINY
  // Thread-safe queue for WiFi events from LibreTiny callback thread.
  // LockFreeQueue on platforms with hardware atomics (RTL87xx, LN882x),
  // FreeRTOSQueue on platforms without (BK72xx).
  static constexpr uint8_t LT_EVENT_QUEUE_SIZE = 16;
#ifdef ESPHOME_THREAD_MULTI_ATOMICS
  // Ring buffer reserves one slot, so +1 for 16 usable slots
  LockFreeQueue<LTWiFiEvent, LT_EVENT_QUEUE_SIZE + 1> event_queue_;
#else
  FreeRTOSQueue<LTWiFiEvent, LT_EVENT_QUEUE_SIZE> event_queue_;
#endif
#endif
  // Last, so the inline network slots do not push the other members past short load offsets
  NetworkList sta_;

 private:
  // Stores a pointer to a string literal (static storage duration).
  // ONLY set from Python-generated code with string literals - never dynamic strings.
  const char *use_address_{nullptr};
};

extern WiFiComponent *global_wifi_component;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Guards WiFiComponent::scan_result_. Invariant: every mutation and every read
/// from outside the main loop holds this lock, and holders only do bounded work
/// (never unbounded waits or network sends). On every platform where the lock is
/// enabled (ESP32, LibreTiny) scan-done events are drained from the event queue
/// on the main loop, so all writers are main-loop there and main-loop reads take
/// no lock. Single-threaded platforms write from driver context and the lock is
/// a no-op. Compiles to nothing unless a cross-task reader is in the build and
/// the platform is multi-threaded (WIFI_SCAN_RESULTS_LOCK_ENABLED).
class ScanResultsLock {
 public:
#ifdef WIFI_SCAN_RESULTS_LOCK_ENABLED
  ScanResultsLock(WiFiComponent *parent) : guard_(parent->scan_result_lock_) {}

 private:
  LockGuard guard_;
#else
  ScanResultsLock(WiFiComponent *) {}
#endif
};

}  // namespace esphome::wifi
#endif
