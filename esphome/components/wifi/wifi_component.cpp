#include "wifi_component.h"
#ifdef USE_WIFI
#include <cassert>
#include <cinttypes>
#include <cmath>
#include <type_traits>

#ifdef USE_ESP32
#include <esp_eap_client.h>
#endif

#if defined(USE_ESP32)
#include <esp_wifi.h>
#endif
#ifdef USE_ESP8266
#include <user_interface.h>
#endif

#include <algorithm>
#include <new>
#include <utility>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/string_ref.h"
#include "esphome/core/util.h"

#ifdef USE_CAPTIVE_PORTAL
#include "esphome/components/captive_portal/captive_portal.h"
#endif
#ifdef USE_WEBSERVER_CAPTIVE
#include "esphome/components/web_server/web_server.h"
#endif

#ifdef USE_IMPROV_BLE
#include "esphome/components/improv_ble/improv_ble_component.h"
#endif

#ifdef USE_IMPROV_SERIAL
#include "esphome/components/improv_serial/improv_serial_component.h"
#endif

#ifdef USE_PROVISIONING
#include "esphome/components/provisioning/provisioning.h"
#endif

namespace esphome::wifi {

ESPHOME_LOG_TAG(TAG, "wifi");

// CompactString implementation
CompactString::CompactString(const char *str, size_t len) {
  if (len > MAX_LENGTH) {
    len = MAX_LENGTH;  // Clamp to max valid length
  }

  this->length_ = len;
  if (len <= INLINE_CAPACITY) {
    // Store inline with null terminator
    this->is_heap_ = 0;
    if (len > 0) {
      std::memcpy(this->storage_, str, len);
    }
    this->storage_[len] = '\0';
  } else {
    // Heap allocate with null terminator
    this->is_heap_ = 1;
    char *heap_data = new char[len + 1];  // NOLINT(cppcoreguidelines-owning-memory)
    std::memcpy(heap_data, str, len);
    heap_data[len] = '\0';
    this->set_heap_ptr_(heap_data);
  }
}

#ifdef USE_ESP8266
CompactString CompactString::from_progmem(ProgmemStr str) {
  char buf[MAX_LENGTH + 1];
  ESPHOME_strncpy_P(buf, reinterpret_cast<const char *>(str), MAX_LENGTH);
  buf[MAX_LENGTH] = '\0';
  return CompactString(buf, strlen(buf));
}
#endif

CompactString::CompactString(const CompactString &other) : CompactString(other.data(), other.size()) {}

CompactString &CompactString::operator=(const CompactString &other) {
  if (this != &other) {
    this->~CompactString();
    new (this) CompactString(other);
  }
  return *this;
}

CompactString::CompactString(CompactString &&other) noexcept : length_(other.length_), is_heap_(other.is_heap_) {
  // Copy full storage (includes null terminator for inline, or pointer for heap). The bytes past the
  // terminator are never read, and a fixed-size copy is 8 bytes of flash smaller than a sized one.
  // NOLINTNEXTLINE(clang-analyzer-unix.cstring.UninitializedRead)
  std::memcpy(this->storage_, other.storage_, INLINE_CAPACITY + 1);
  other.length_ = 0;
  other.is_heap_ = 0;
  other.storage_[0] = '\0';
}

CompactString &CompactString::operator=(CompactString &&other) noexcept {
  if (this != &other) {
    this->~CompactString();
    new (this) CompactString(std::move(other));
  }
  return *this;
}

CompactString::~CompactString() {
  if (this->is_heap_) {
    delete[] this->get_heap_ptr_();  // NOLINT(cppcoreguidelines-owning-memory)
  }
}

bool CompactString::operator==(const CompactString &other) const {
  return this->size() == other.size() && std::memcmp(this->data(), other.data(), this->size()) == 0;
}
bool CompactString::operator==(const StringRef &other) const {
  return this->size() == other.size() && std::memcmp(this->data(), other.c_str(), this->size()) == 0;
}

/// WiFi Retry Logic - Priority-Based BSSID Selection
///
/// The WiFi component uses a state machine with priority degradation to handle connection failures
/// and automatically cycle through different BSSIDs in mesh networks or multiple configured networks.
///
/// Normal Connection Flow (SCAN_BASED):
/// ┌──────────────────────────────────────────────────────────────────────┐
/// │                      Fast Connect Path (Optional)                    │
/// ├──────────────────────────────────────────────────────────────────────┤
/// │  Entered if: configuration has 'fast_connect: true'                  │
/// │  Optimization to skip scanning when possible:                        │
/// │                                                                      │
/// │  1. INITIAL_CONNECT → Try one of:                                    │
/// │     a) Saved BSSID+channel (from previous boot)                      │
/// │     b) First configured non-hidden network (any BSSID)               │
/// │                          ↓                                           │
/// │     [FAILED] → Check if more configured networks available           │
/// │                          ↓                                           │
/// │  2. FAST_CONNECT_CYCLING_APS → Try remaining configured networks     │
/// │                                (1 attempt each, any BSSID)           │
/// │                          ↓                                           │
/// │     [All Failed] → Fall through to explicit hidden or scanning       │
/// │                                                                      │
/// │  Note: Fast connect data saved from previous successful connection   │
/// └──────────────────────────────────────────────────────────────────────┘
///                          ↓
/// ┌──────────────────────────────────────────────────────────────────────┐
/// │              Explicit Hidden Networks Path (Optional)                │
/// ├──────────────────────────────────────────────────────────────────────┤
/// │  Entered if: first configured network has 'hidden: true'             │
/// │                                                                      │
/// │  1. EXPLICIT_HIDDEN → Try consecutive hidden networks (1 attempt)    │
/// │                       Stop when visible network reached              │
/// │                          ↓                                           │
/// │     Example: Hidden1, Hidden2, Visible1, Hidden3, Visible2           │
/// │              Try: Hidden1, Hidden2 (stop at Visible1)                │
/// │                          ↓                                           │
/// │     [All Failed] → Fall back to scan-based connection                │
/// │                                                                      │
/// │  Note: Fast connect saves BSSID after first successful connection,   │
/// │        so subsequent boots use fast path instead of hidden mode      │
/// └──────────────────────────────────────────────────────────────────────┘
///                          ↓
/// ┌──────────────────────────────────────────────────────────────────────┐
/// │                    Scan-Based Connection Path                        │
/// ├──────────────────────────────────────────────────────────────────────┤
/// │                                                                      │
/// │  1. SCAN → Sort by priority (highest first), then RSSI               │
/// │     ┌─────────────────────────────────────────────────┐              │
/// │     │ scan_result_[0] = Best BSSID (highest priority) │              │
/// │     │ scan_result_[1] = Second best                   │              │
/// │     │ scan_result_[2] = Third best                    │              │
/// │     └─────────────────────────────────────────────────┘              │
/// │                          ↓                                           │
/// │  2. SCAN_CONNECTING → Try scan_result_[0] (2 attempts)               │
/// │                       (Visible1, Visible2 from example above)        │
/// │                          ↓                                           │
/// │  3. FAILED → Decrease priority: 0.0 → -1.0 → -2.0                    │
/// │              (stored in persistent sta_priorities_)                  │
/// │                          ↓                                           │
/// │  4. Check for hidden networks:                                       │
/// │     - If found → RETRY_HIDDEN (try SSIDs not in scan, 1 attempt)     │
/// │       Skip hidden networks before first visible one                  │
/// │       (Skip Hidden1/Hidden2, try Hidden3 from example)               │
/// │     - If none → Skip RETRY_HIDDEN, go to step 5                      │
/// │                          ↓                                           │
/// │  5. FAILED → RESTARTING_ADAPTER                                      │
/// │     - Normal: restart adapter, clear state                           │
/// │     - AP/DPP/improv active: skip restart, just disconnect            │
/// │                          ↓                                           │
/// │  6. Loop back to start:                                              │
/// │     - If first network is hidden → EXPLICIT_HIDDEN (retry cycle)     │
/// │     - If AP/DPP/improv active → RETRY_HIDDEN (blind retry, see below)│
/// │       (portal and improv_ble scan once first, for their network list)│
/// │     - Otherwise → SCAN_CONNECTING (rescan)                           │
/// │                          ↓                                           │
/// │  7. RESCAN → Apply stored priorities, sort again                     │
/// │     ┌─────────────────────────────────────────────────┐              │
/// │     │ scan_result_[0] = BSSID B (priority 0.0)  ← NEW │              │
/// │     │ scan_result_[1] = BSSID C (priority 0.0)        │              │
/// │     │ scan_result_[2] = BSSID A (priority -2.0) ← OLD │              │
/// │     └─────────────────────────────────────────────────┘              │
/// │                          ↓                                           │
/// │  8. SCAN_CONNECTING → Try scan_result_[0] (next best)                │
/// │                                                                      │
/// │  Key: Priority system cycles through BSSIDs ACROSS scan cycles       │
/// │       Full retry cycle: EXPLICIT_HIDDEN → SCAN → RETRY_HIDDEN        │
/// │       Always try best available BSSID (scan_result_[0])              │
/// └──────────────────────────────────────────────────────────────────────┘
///
/// Retry Phases:
/// - INITIAL_CONNECT: Try saved BSSID+channel (fast_connect), or fall back to normal flow
/// - FAST_CONNECT_CYCLING_APS: Cycle through remaining configured networks (1 attempt each, fast_connect only)
/// - EXPLICIT_HIDDEN: Try consecutive networks marked hidden:true before scanning (1 attempt per SSID)
/// - SCAN_CONNECTING: Connect using scan results (2 attempts per BSSID)
/// - RETRY_HIDDEN: Behavior controlled by RetryHiddenMode:
///   * SCAN_BASED: Try networks not found in scan (truly hidden, 1 attempt per SSID)
///   * BLIND_RETRY: Cycle through ALL networks when scanning disabled (AP active)
/// - RESTARTING_ADAPTER: Restart WiFi adapter to clear stuck state (restart skipped if AP active)
///
/// Hidden Network Handling:
/// - Networks marked 'hidden: true' before first non-hidden → Tried in EXPLICIT_HIDDEN phase
/// - Networks marked 'hidden: true' after first non-hidden → Tried in RETRY_HIDDEN phase
/// - After successful connection, fast_connect saves BSSID → subsequent boots use fast path
/// - Networks not in scan results → Tried in RETRY_HIDDEN phase
/// - Networks visible in scan + not marked hidden → Skipped in RETRY_HIDDEN phase
/// - Networks marked 'hidden: true' always use hidden mode, even if broadcasting SSID
///
/// ┌──────────────────────────────────────────────────────────────────────┐
/// │        Captive Portal / Improv Mode (AP active, scanning disabled)   │
/// ├──────────────────────────────────────────────────────────────────────┤
/// │  When captive_portal or improv_ble is active, WiFi scanning is       │
/// │  disabled because it disrupts AP clients (radio leaves AP channel    │
/// │  to hop through other channels, causing client disconnections).      │
/// │                                                                      │
/// │  Flow with RetryHiddenMode::BLIND_RETRY:                             │
/// │                                                                      │
/// │  1. RESTARTING_ADAPTER → In this mode, skip adapter restart and      │
/// │     just disconnect (normal mode restarts the adapter)               │
/// │     - Sets retry_hidden_mode_ = BLIND_RETRY                          │
/// │     - Enter extended cooldown (30s vs normal 500ms)                  │
/// │                          ↓                                           │
/// │  2. determine_next_phase_() returns RETRY_HIDDEN (skips scanning),   │
/// │     after one scan for the network list once the portal opens or     │
/// │     improv_ble starts                                                │
/// │                          ↓                                           │
/// │  3. RETRY_HIDDEN with BLIND_RETRY mode:                              │
/// │     - find_next_hidden_sta_() ignores scan_result_                   │
/// │     - ALL configured networks become candidates                      │
/// │     - Cycles through networks: Net1 → Net2 → Net3 → ...              │
/// │                          ↓                                           │
/// │  4. After exhausting all networks → Back to RESTARTING_ADAPTER       │
/// │     - Loop continues until connection succeeds or user configures    │
/// │       new credentials via captive portal                             │
/// │                                                                      │
/// │  The 30s cooldown gives users time to interact with captive portal   │
/// │  without constant connection attempts disrupting the AP.             │
/// └──────────────────────────────────────────────────────────────────────┘
///
/// ┌──────────────────────────────────────────────────────────────────────┐
/// │              Post-Connect Roaming (for stationary devices)           │
/// ├──────────────────────────────────────────────────────────────────────┤
/// │  Purpose: Handle AP reboot or power loss scenarios where device      │
/// │           connects to suboptimal AP and never switches back          │
/// │                                                                      │
/// │  State Machine (RoamingState):                                       │
/// │                                                                      │
/// │    ┌─────────────────────────────────────────────────────────────┐   │
/// │    │                         IDLE                                │   │
/// │    │  (waiting for 5 min timer, attempts < 3)                    │   │
/// │    └─────────────────────────┬───────────────────────────────────┘   │
/// │                              │ 5 min elapsed, RSSI < -49 dBm         │
/// │                              ↓                                       │
/// │    ┌─────────────────────────────────────────────────────────────┐   │
/// │    │                       SCANNING                              │   │
/// │    │  (attempts++ in check_roaming_ before entering this state)  │   │
/// │    └─────────────────────────┬───────────────────────────────────┘   │
/// │                              │                                       │
/// │               ┌──────────────┼──────────────┐                        │
/// │               ↓              ↓              ↓                        │
/// │         disconnect    no better AP    +10 dB better AP               │
/// │               │              │              │                        │
/// │               ↓              ↓              ↓                        │
/// │    ┌──────────────────────────────┐  ┌──────────────────────────┐    │
/// │    │  → RECONNECTING              │  │        CONNECTING        │    │
/// │    │  (counter preserved)         │  │  (process_roaming_scan_) │    │
/// │    └──────────────────────────────┘  └────────────┬─────────────┘    │
/// │                                                  │                   │
/// │                              ┌───────────────────┴───────────────┐   │
/// │                              ↓                                   ↓   │
/// │                        SUCCESS                              FAILED   │
/// │                              │                                   │   │
/// │                              ↓                                   ↓   │
/// │    ┌──────────────────────────────────┐    ┌─────────────────────────┐
/// │    │  → IDLE                          │    │      RECONNECTING       │
/// │    │  (counter reset to 0)            │    │  (retry_connect called) │
/// │    └──────────────────────────────────┘    └───────────┬─────────────┘
/// │                                                        │             │
/// │                                              ┌─────────┴─────────┐   │
/// │                                              ↓                   ↓   │
/// │                                      on target BSSID    on other AP  │
/// │                                              │                   │   │
/// │                                              ↓                   ↓   │
/// │                                   ┌──────────────────┐ ┌────────────┐│
/// │                                   │  → IDLE          │ │  → IDLE    ││
/// │                                   │  (counter reset) │ │  (counter  ││
/// │                                   │  (roam worked!)  │ │  preserved)││
/// │                                   └──────────────────┘ └────────────┘│
/// │                                                                      │
/// │  Key behaviors:                                                      │
/// │  - After 3 checks: attempts >= 3, stop checking                      │
/// │  - Non-roaming disconnect: clear_roaming_state_() resets counter     │
/// │  - Disconnect during scan (SCANNING→RECONNECTING): counter preserved │
/// │  - Disconnect after scan (within grace period): counter preserved    │
/// │  - Roaming success (CONNECTING→IDLE): counter reset (can roam again) │
/// │  - Roaming success via retry (on target BSSID): counter reset        │
/// │  - Roaming fail (RECONNECTING on other AP): counter preserved        │
/// └──────────────────────────────────────────────────────────────────────┘

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_INFO
#ifdef USE_WIFI_PHY_MODE
// Use if-chain instead of switch to avoid jump table in RODATA (wastes RAM on ESP8266)
static const LogString *phy_mode_to_log_string(WiFi8266PhyMode mode) {
  if (mode == WIFI_8266_PHY_MODE_11B)
    return LOG_STR("11B");
  if (mode == WIFI_8266_PHY_MODE_11G)
    return LOG_STR("11G");
  if (mode == WIFI_8266_PHY_MODE_11N)
    return LOG_STR("11N");
  return LOG_STR("Auto");
}
#endif
// Use if-chain instead of switch to avoid jump table in RODATA (wastes RAM on ESP8266)
static const LogString *retry_phase_to_log_string(WiFiRetryPhase phase) {
  if (phase == WiFiRetryPhase::INITIAL_CONNECT)
    return LOG_STR("INITIAL_CONNECT");
#ifdef USE_WIFI_FAST_CONNECT
  if (phase == WiFiRetryPhase::FAST_CONNECT_CYCLING_APS)
    return LOG_STR("FAST_CONNECT_CYCLING");
#endif
  if (phase == WiFiRetryPhase::EXPLICIT_HIDDEN)
    return LOG_STR("EXPLICIT_HIDDEN");
  if (phase == WiFiRetryPhase::SCAN_CONNECTING)
    return LOG_STR("SCAN_CONNECTING");
  if (phase == WiFiRetryPhase::RETRY_HIDDEN)
    return LOG_STR("RETRY_HIDDEN");
  if (phase == WiFiRetryPhase::RESTARTING_ADAPTER)
    return LOG_STR("RESTARTING");
  return LOG_STR("UNKNOWN");
}
#endif  // ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_INFO

bool WiFiComponent::went_through_explicit_hidden_phase_() const {
  // If first configured network is marked hidden, we went through EXPLICIT_HIDDEN phase
  // This means those networks were already tried and should be skipped in RETRY_HIDDEN
  return !this->sta_.empty() && this->sta_[0].get_hidden();
}

int8_t WiFiComponent::find_first_non_hidden_index_() const {
  // Find the first network that is NOT marked hidden:true
  // This is where EXPLICIT_HIDDEN phase would have stopped
  for (size_t i = 0; i < this->sta_.size(); i++) {
    if (!this->sta_[i].get_hidden()) {
      return static_cast<int8_t>(i);
    }
  }
  return -1;  // All networks are hidden
}

// 2 attempts per BSSID in SCAN_CONNECTING phase
// Rationale: This is the ONLY phase where we decrease BSSID priority, so we must be very sure.
// Auth failures are common immediately after scan due to WiFi stack state transitions.
// Trying twice filters out false positives and prevents unnecessarily marking a good BSSID as bad.
// After 2 genuine failures, priority degradation ensures we skip this BSSID on subsequent scans.
static constexpr uint8_t WIFI_RETRY_COUNT_PER_BSSID = 2;

// 1 attempt per SSID in RETRY_HIDDEN phase
// Rationale: Try hidden mode once, then rescan to get next best BSSID via priority system
static constexpr uint8_t WIFI_RETRY_COUNT_PER_SSID = 1;

// 1 attempt per AP in fast_connect mode (INITIAL_CONNECT and FAST_CONNECT_CYCLING_APS)
// Rationale: Fast connect prioritizes speed - try each AP once to find a working one quickly
static constexpr uint8_t WIFI_RETRY_COUNT_PER_AP = 1;

/// Cooldown duration in milliseconds after adapter restart or repeated failures
/// Allows WiFi hardware to stabilize before next connection attempt
static constexpr uint32_t WIFI_COOLDOWN_DURATION_MS = 500;
#ifdef USE_WIFI_AP
/// Whether the radio runs the fallback AP on its own, without STA alongside.
#ifdef USE_WIFI_AP_EXCLUSIVE
static constexpr bool WIFI_AP_EXCLUSIVE = true;
#else
static constexpr bool WIFI_AP_EXCLUSIVE = false;
#endif
#endif
#ifdef USE_WIFI_AP_EXCLUSIVE
/// On a radio that cannot run the AP and STA together: how long the fallback
/// AP stays up while nobody uses it before it pauses so the networks can be
/// tried again, and how long new credentials give the portal to answer
/// before the AP drops.
static constexpr uint32_t WIFI_AP_EXCLUSIVE_DWELL_MS = 300000;
/// The AP pauses after this long even with clients counted, so a lost
/// disconnect event cannot keep the networks from being tried for good.
static constexpr uint32_t WIFI_AP_EXCLUSIVE_MAX_DWELL_MS = 3 * WIFI_AP_EXCLUSIVE_DWELL_MS;
static constexpr uint32_t WIFI_AP_EXCLUSIVE_HANDOVER_MS = 1000;
#endif
// Every AP is a provisioning surface except a bridge without captive_portal
#if defined(USE_WIFI_AP) && (!defined(USE_WIFI_AP_WISP) || defined(USE_WIFI_AP_WISP_PORTAL))
#define WIFI_AP_HAS_PORTAL
#endif
// On an AP that stays up the portal follows the station: served while it is down, ended when it connects
#if defined(USE_WIFI_AP_PERSISTENT) && defined(WIFI_AP_HAS_PORTAL) && \
    (defined(USE_CAPTIVE_PORTAL) || defined(USE_WEBSERVER_CAPTIVE))
#define WIFI_AP_PORTAL_FOLLOWS_STA
/// Keeps a roaming scan or a brief drop from serving the portal again
static constexpr uint32_t WIFI_PORTAL_REOPEN_DELAY_MS = 10000;
#endif

/// Cooldown duration when fallback AP is active and captive portal may be running
/// Longer interval gives users time to configure WiFi without constant connection attempts
/// While connecting, WiFi can't beacon the AP properly, so needs longer cooldown
static constexpr uint32_t WIFI_COOLDOWN_WITH_AP_ACTIVE_MS = 30000;

/// Timeout for WiFi scan operations
/// This is a fallback in case we don't receive a scan done callback from the WiFi driver.
/// Normal scans complete via callback; this only triggers if something goes wrong.
static constexpr uint32_t WIFI_SCAN_TIMEOUT_MS = 31000;

/// How often a scan the driver refused to start is asked for again, within WIFI_SCAN_TIMEOUT_MS.
/// A driver refuses a scan while it is joining a network (ESP-Hosted co-processors before 2.12.0 join one by
/// themselves after every boot).
static constexpr uint32_t WIFI_SCAN_RETRY_INTERVAL_MS = 500;

/// Timeout for WiFi connection attempts
/// This is a fallback in case we don't receive connection success/failure callbacks.
/// Some platforms (especially LibreTiny/Beken) can take 30-60 seconds to connect,
/// particularly with fast_connect enabled where no prior scan provides channel info.
/// Do not lower this value - connection failures are detected via callbacks, not timeout.
/// If this timeout fires prematurely while a connection is still in progress, it causes
/// cascading failures: the subsequent scan will also fail because the WiFi driver is
/// still busy with the previous connection attempt.
static constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 46000;

static constexpr uint8_t get_max_retries_for_phase(WiFiRetryPhase phase) {
  switch (phase) {
    case WiFiRetryPhase::INITIAL_CONNECT:
#ifdef USE_WIFI_FAST_CONNECT
    case WiFiRetryPhase::FAST_CONNECT_CYCLING_APS:
#endif
      // INITIAL_CONNECT and FAST_CONNECT_CYCLING_APS both use 1 attempt per AP (fast_connect mode)
      return WIFI_RETRY_COUNT_PER_AP;
    case WiFiRetryPhase::EXPLICIT_HIDDEN:
      // Explicitly hidden network: 1 attempt (user marked as hidden, try once then scan)
      return WIFI_RETRY_COUNT_PER_SSID;
    case WiFiRetryPhase::SCAN_CONNECTING:
      // Scan-based phase: 2 attempts per BSSID (handles transient auth failures after scan)
      return WIFI_RETRY_COUNT_PER_BSSID;
    case WiFiRetryPhase::RETRY_HIDDEN:
      // Hidden network mode: 1 attempt per SSID
      return WIFI_RETRY_COUNT_PER_SSID;
    default:
      return WIFI_RETRY_COUNT_PER_BSSID;
  }
}

static void apply_scan_result_to_params(WiFiAP &params, const WiFiScanResult &scan) {
  params.set_hidden(false);
  params.set_ssid(scan.get_ssid());
  params.set_bssid(scan.get_bssid());
  params.set_channel(scan.get_channel());
}

bool WiFiComponent::needs_scan_results_() const {
  // Only SCAN_CONNECTING phase needs scan results
  if (this->retry_phase_ != WiFiRetryPhase::SCAN_CONNECTING) {
    return false;
  }
  // Need scan if we have no results or no matching networks
  return this->scan_result_.empty() || !this->scan_result_[0].get_matches();
}

bool WiFiComponent::ssid_was_seen_in_scan_(const CompactString &ssid) const {
  // Check if this SSID is configured as hidden
  // If explicitly marked hidden, we should always try hidden mode regardless of scan results
  for (const auto &conf : this->sta_) {
    if (conf.ssid_ == ssid && conf.get_hidden()) {
      return false;  // Treat as not seen - force hidden mode attempt
    }
  }

  // Otherwise, check if we saw it in scan results
  for (const auto &scan : this->scan_result_) {
    if (scan.ssid_ == ssid) {
      return true;
    }
  }
  return false;
}

bool WiFiComponent::needs_full_scan_results_() const {
  // Set by code generation, as the first scan starts before any listener registers
  if (this->full_scan_results_ || this->keep_scan_results_) {
    return true;
  }

#ifdef USE_WIFI_NETWORK_LIST_SCAN
  if (this->network_list_scan_) {
    return true;
  }
#endif

#ifdef USE_CAPTIVE_PORTAL
  // Captive portal needs full results when active (showing network list to user)
  if (captive_portal::global_captive_portal != nullptr && captive_portal::global_captive_portal->is_active()) {
    return true;
  }
#endif

#ifdef USE_IMPROV_SERIAL
  // Improv serial needs results during provisioning (before connected)
  if (improv_serial::global_improv_serial_component != nullptr && !this->is_connected()) {
    return true;
  }
#endif

#ifdef USE_IMPROV_BLE
  // BLE improv also needs results during provisioning
  if (improv_ble::global_improv_component != nullptr && improv_ble::global_improv_component->is_active()) {
    return true;
  }
#endif

  return false;
}

const char *WiFiComponent::scan_driver_filter_() const {
  // Filtering keeps the WiFi library from holding a record of every AP in range during the scan
  // The driver takes one SSID: that of the current network while roaming, else that of the only network
  const WiFiAP *network = nullptr;
  if (this->is_roaming_scan_active()) {
    network = this->get_selected_sta_();
  } else if (this->sta_.size() == 1) {
    network = &this->sta_[0];
  }
  if (network == nullptr || this->needs_full_scan_results_())
    return nullptr;
#if defined(USE_WIFI_AP) && (defined(USE_CAPTIVE_PORTAL) || defined(USE_HOST))  // host: unit tests
  // The portal is about to open on the fallback AP and can then list the networks of this scan
  if (this->has_ap() && !this->ap_setup_ && !this->connected_ && this->ap_timeout_ != 0 &&
      fallback_ap_due_during_scan(this->ap_timeout_, App.get_loop_component_start_time() - this->last_connected_)) {
    return nullptr;
  }
#endif
  const CompactString &ssid = network->ssid_;
  // The ESP8266 SDK copies the SSID into 32 bytes without checking its length
  if (ssid.empty() || ssid.size() >= SSID_BUFFER_SIZE)
    return nullptr;
  return ssid.c_str();
}

const WiFiAP *WiFiComponent::find_configured_network_(const char *ssid, const uint8_t *bssid) const {
  // Hidden networks in scan results have empty SSIDs - skip them
  if (ssid[0] == '\0') {
    return nullptr;
  }
  for (const auto &sta : this->sta_) {
    // Skip hidden network configs (they don't appear in normal scans)
    if (sta.get_hidden()) {
      continue;
    }
    // For BSSID-only configs (empty SSID), match by BSSID
    if (sta.ssid_.empty()) {
      if (sta.has_bssid() && std::memcmp(sta.get_bssid().data(), bssid, 6) == 0) {
        return &sta;
      }
      continue;
    }
    // Match by SSID
    if (sta.ssid_ == ssid) {
      return &sta;
    }
  }
  return nullptr;
}

void __attribute__((flatten)) WiFiComponent::set_sta_priority(bssid_t bssid, int8_t priority) {
  for (auto &it : this->sta_priorities_) {
    if (it.bssid == bssid) {
      it.priority = priority;
      return;
    }
  }
  this->sta_priorities_.push_back(WiFiSTAPriority{
      .bssid = bssid,
      .priority = priority,
  });
}

void WiFiComponent::log_discarded_scan_result_(const char *ssid, const uint8_t *bssid, int8_t rssi, uint8_t channel) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  // Skip logging during roaming scans to avoid log buffer overflow
  // (roaming scans typically find many networks but only care about same-SSID APs)
  if (this->is_roaming_scan_active()) {
    return;
  }
  char bssid_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  format_mac_addr_upper(bssid, bssid_s);
  ESP_LOGV(TAG, "- " LOG_SECRET("'%s'") " " LOG_SECRET("(%s)") " %ddB Ch:%u", ssid, bssid_s, rssi, channel);
#endif
}

int8_t WiFiComponent::find_next_hidden_sta_(int8_t start_index) {
  // Find next SSID to try in RETRY_HIDDEN phase.
  //
  // This function operates in two modes based on retry_hidden_mode_:
  //
  // 1. SCAN_BASED mode:
  //    After SCAN_CONNECTING phase, only returns networks that were NOT visible
  //    in the scan (truly hidden networks that need probe requests).
  //
  // 2. BLIND_RETRY mode:
  //    When captive portal/improv is active, scanning is skipped to avoid
  //    disrupting the AP. In this mode, ALL configured networks are returned
  //    as candidates, cycling through them sequentially. This allows the device
  //    to keep trying all networks while users configure WiFi via captive portal.
  //
  // Additionally, if EXPLICIT_HIDDEN phase was executed (first network marked hidden:true),
  // those networks are skipped here since they were already tried.
  //
  bool include_explicit_hidden = !this->went_through_explicit_hidden_phase_();
  // Start searching from start_index + 1
  for (size_t i = start_index + 1; i < this->sta_.size(); i++) {
    const auto &sta = this->sta_[i];

    // Skip networks that were already tried in EXPLICIT_HIDDEN phase
    // Those are: networks marked hidden:true that appear before the first non-hidden network
    // If all networks are hidden (first_non_hidden_idx == -1), skip all of them
    if (!include_explicit_hidden && sta.get_hidden()) {
      int8_t first_non_hidden_idx = this->find_first_non_hidden_index_();
      if (first_non_hidden_idx < 0 || static_cast<int8_t>(i) < first_non_hidden_idx) {
        ESP_LOGD(TAG, "Skipping " LOG_SECRET("'%s'") " (explicit hidden, already tried)", sta.ssid_.c_str());
        continue;
      }
    }

    // In BLIND_RETRY mode, treat all networks as candidates
    // In SCAN_BASED mode, only retry networks that weren't seen in the scan
    if (this->retry_hidden_mode_ == RetryHiddenMode::BLIND_RETRY || !this->ssid_was_seen_in_scan_(sta.ssid_)) {
      ESP_LOGD(TAG, "Hidden candidate " LOG_SECRET("'%s'") " at index %d", sta.ssid_.c_str(), static_cast<int>(i));
      return static_cast<int8_t>(i);
    }
    ESP_LOGD(TAG, "Skipping hidden retry for visible network " LOG_SECRET("'%s'"), sta.ssid_.c_str());
  }
  // No hidden SSIDs found
  return -1;
}

void WiFiComponent::start_initial_connection_() {
  // If first network (highest priority) is explicitly marked hidden, try it first before scanning
  // This respects user's priority order when they explicitly configure hidden networks
  if (!this->sta_.empty() && this->sta_[0].get_hidden()) {
    ESP_LOGI(TAG, "Starting with explicit hidden network (highest priority)");
    this->selected_sta_index_ = 0;
    this->retry_phase_ = WiFiRetryPhase::EXPLICIT_HIDDEN;
    WiFiAP params = this->build_params_for_current_phase_();
    this->start_connecting(params);
  } else {
    this->start_scanning();
  }
}

#if defined(USE_ESP32) && defined(USE_WIFI_WPA2_EAP) && ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
static const char *eap_phase2_to_str(esp_eap_ttls_phase2_types type) {
  switch (type) {
    case ESP_EAP_TTLS_PHASE2_PAP:
      return "pap";
    case ESP_EAP_TTLS_PHASE2_CHAP:
      return "chap";
    case ESP_EAP_TTLS_PHASE2_MSCHAP:
      return "mschap";
    case ESP_EAP_TTLS_PHASE2_MSCHAPV2:
      return "mschapv2";
    case ESP_EAP_TTLS_PHASE2_EAP:
      return "eap";
    default:
      return "unknown";
  }
}
#endif

void WiFiComponent::setup() {
  this->wifi_pre_setup_();

#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
  // Create semaphore for high-performance mode requests
  // Start at 0, increment on request, decrement on release
  this->high_performance_semaphore_ = xSemaphoreCreateCounting(UINT32_MAX, 0);
  if (this->high_performance_semaphore_ == nullptr) {
    ESP_LOGE(TAG, "Failed semaphore");
  }

  // Store the configured power save mode as baseline
  this->configured_power_save_ = this->power_save_;
#endif

#if defined(USE_PROVISIONING) && (defined(USE_WIFI_DPP) || defined(WIFI_AP_HAS_PORTAL))
  // The access point, the portals on it and the DPP listen are provisioning surfaces: once the
  // window has closed, end them (mirrors the teardown on a successful connection). The blocks in
  // loop() that start them are gated so none of them is started again afterwards. An AP that
  // stays up only loses its portal.
  if (provisioning::global_provisioning_manager != nullptr) {
    provisioning::global_provisioning_manager->add_on_closed_callback([this]() {
#ifdef USE_WIFI_DPP
      this->stop_dpp_listen_();
#endif
#ifdef WIFI_AP_HAS_PORTAL
      this->end_ap_portal_();  // no-op when nothing is active, so not tied to ap_setup_
#ifndef USE_WIFI_AP_PERSISTENT
      if (this->ap_setup_) {
        ESP_LOGD(TAG, "Provisioning window closed; disabling AP");
#ifdef USE_WIFI_AP_EXCLUSIVE
        // The networks wait while the AP runs on its own; hand them the radio
        // now rather than at the end of the dwell.
        if (this->state_ == WIFI_COMPONENT_STATE_AP && this->has_sta()) {
          this->pause_exclusive_ap_();
          return;
        }
#endif
        this->disable_ap_();
      }
#endif  // !USE_WIFI_AP_PERSISTENT
#endif  // WIFI_AP_HAS_PORTAL
    });
  }
#endif

  // Here, not in start(): every wifi.enable() runs start(), and each make_preference() call allocates
  uint32_t hash = this->has_sta() ? App.get_config_version_hash() : 88491487UL;

  this->pref_ = global_preferences->make_preference<wifi::SavedWifiSettings>(hash, true);
#ifdef USE_WIFI_FAST_CONNECT
#ifdef USE_WIFI_FAST_CONNECT_IN_FLASH
  const bool fast_connect_in_flash = true;
#else
  const bool fast_connect_in_flash = false;
#endif
  this->fast_connect_pref_ =
      global_preferences->make_preference<wifi::SavedWifiFastConnectSettings>(hash + 1, fast_connect_in_flash);
#endif
#ifdef USE_WIFI_LEASE_CACHE
#ifdef USE_WIFI_LEASE_CACHE_IN_FLASH
  const bool lease_cache_in_flash = true;
#else
  const bool lease_cache_in_flash = false;
#endif
  this->lease_cache_pref_ =
      global_preferences->make_preference<wifi::SavedWifiLeaseSettings>(hash + 2, lease_cache_in_flash);
#endif

  // Once, so that wifi.enable does not replace networks that were set since
  SavedWifiSettings save{};
  // Older versions could save an empty name after a failed wifi.configure
  if (this->pref_.load(&save) && save.ssid[0] != '\0') {
    ESP_LOGD(TAG, "Loaded settings: %s", save.ssid);

    WiFiAP sta{};
    sta.set_ssid(save.ssid);
    sta.set_password(save.password);
    this->set_sta(sta);
  }

  if (this->enable_on_boot_) {
#ifdef USE_ESP32
    this->wifi_lazy_init_();
#endif
    this->start();
  } else {
    this->state_ = WIFI_COMPONENT_STATE_DISABLED;
  }
#ifdef USE_WIFI_BAND_MODE_SELECT
  // An earlier select.set (on_boot) already published its option. Publishing Auto can run on_value actions such as
  // wifi.enable immediately.
  if (!this->band_mode_select_->has_state())
    this->band_mode_select_->publish_state(size_t{0});
#endif
}

void WiFiComponent::apply_radio_settings_() {
  if (!std::isnan(this->output_power_) && !this->wifi_apply_output_power_(this->output_power_)) {
    ESP_LOGV(TAG, "Setting Output Power Option failed");
  }
  if (!this->wifi_apply_power_save_()) {
    ESP_LOGV(TAG, "Setting Power Save Option failed");
  }
}

void WiFiComponent::start() {
  ESP_LOGCONFIG(TAG, "Starting");
  // The loop's time, not millis(): a wifi.enable from a trigger in this pass must not stamp a time after now
  this->set_last_connected_(App.get_loop_component_start_time());

#ifdef USE_WIFI_LEASE_CACHE
  this->load_lease_settings_();
#endif

  if (this->has_sta()) {
    this->wifi_sta_pre_setup_();
#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
    // Synchronize power_save_ with semaphore state before applying
    if (this->high_performance_semaphore_ != nullptr) {
      UBaseType_t semaphore_count = uxSemaphoreGetCount(this->high_performance_semaphore_);
      if (semaphore_count > 0) {
        this->power_save_ = WIFI_POWER_SAVE_NONE;
        this->is_high_performance_mode_ = true;
      } else {
        this->power_save_ = this->configured_power_save_;
        this->is_high_performance_mode_ = false;
      }
    }
#endif
    this->apply_radio_settings_();

    this->transition_to_phase_(WiFiRetryPhase::INITIAL_CONNECT);
#ifdef USE_WIFI_FAST_CONNECT
    WiFiAP params;
    bool loaded_fast_connect = this->load_fast_connect_settings_(params);
    // Fast connect optimization: only use when we have saved BSSID+channel data
    // Without saved data, try first configured network or use normal flow
    if (loaded_fast_connect) {
      ESP_LOGI(TAG, "Starting fast_connect (saved) " LOG_SECRET("'%s'"), params.ssid_.c_str());
      this->start_connecting(params);
    } else if (!this->sta_.empty() && !this->sta_[0].get_hidden()) {
      // No saved data, but have configured networks - try first non-hidden network
      ESP_LOGI(TAG, "Starting fast_connect (config) " LOG_SECRET("'%s'"), this->sta_[0].ssid_.c_str());
      this->selected_sta_index_ = 0;
      params = this->build_params_for_current_phase_();
      this->start_connecting(params);
    } else {
      // No saved data and (no networks OR first is hidden) - use normal flow
      this->start_initial_connection_();
    }
#else
    // Without fast_connect: go straight to scanning (or hidden mode if all networks are hidden)
    this->start_initial_connection_();
#endif
#ifdef WIFI_AP_HAS_PORTAL
  } else if (this->has_ap()) {  // a bridge without a portal waits in loop() for the upstream's resolver
    this->setup_ap_config_();
    this->start_portal_scan_();
    this->start_ap_portal_();
#endif  // WIFI_AP_HAS_PORTAL
  }
#ifdef USE_WIFI_DPP
  // Without networks there is nothing to try first, so listen for a configurator right away
  if (!this->has_sta() && this->is_dpp_active_() && this->wifi_mode_(true, {}))
    this->start_dpp_listen_(millis());
#endif
#ifdef USE_RTL87XX
  // Realtek starts lwIP on the first mode change; web_server's listener blocks forever until then
  if (!this->has_sta() && !this->has_ap())
    this->wifi_mode_(true, {});
#endif
#ifdef USE_IMPROV_BLE
  if (!this->has_sta() && improv_ble::global_improv_component != nullptr) {
    if (this->wifi_mode_(true, {}))
      improv_ble::global_improv_component->start();
  }
#endif
  this->wifi_apply_hostname_();
}

void WiFiComponent::restart_adapter() {
  ESP_LOGW(TAG, "Restarting adapter");
  this->wifi_mode_(false, {});
  // Clear error flag here because restart_adapter() enters COOLDOWN state,
  // and check_connecting_finished() is called after cooldown without going
  // through start_connecting() first. Without this clear, stale errors would
  // trigger spurious "failed (callback)" logs. The canonical clear location
  // is in start_connecting() (ESP8266 also clears after wifi_station_connect()).
  this->error_from_callback_ = false;
}

void WiFiComponent::loop() {
  bool events_processed = this->wifi_loop_();
  const uint32_t now = App.get_loop_component_start_time();
  // Connection state can only change when events are processed (ESP-IDF/LibreTiny)
  // or polled (ESP8266/Pico W). Skip the expensive wifi_sta_connect_status_() call
  // when no events arrived and we're already in steady state.
  // Must also run when connected_ is false — after state transitions to STA_CONNECTED,
  // connected_ won't be set until update_connected_state_() runs.
  if (events_processed || !this->connected_) {
    this->update_connected_state_();
  }

#if defined(USE_WIFI_AP_START_TRIGGER) || defined(USE_WIFI_AP_STOP_TRIGGER) || defined(USE_WIFI_AP_START_LISTENERS)
  // ap_setup_ is set only once the AP is fully up; firing from loop() keeps actions from
  // re-entering setup_ap_config_()
  if (const bool ap_up = this->ap_setup_; ap_up != this->handled_ap_state_) {
    this->handled_ap_state_ = ap_up;
#ifdef USE_WIFI_AP_START_TRIGGER
    if (ap_up && this->on_ap_start_ != nullptr)
      this->on_ap_start_();
#endif
#ifdef USE_WIFI_AP_START_LISTENERS
    if (ap_up)
      this->ap_start_callbacks_.call();
#endif
#ifdef USE_WIFI_AP_STOP_TRIGGER
    if (!ap_up && this->on_ap_stop_ != nullptr)
      this->on_ap_stop_();
#endif
  }
#endif  // USE_WIFI_AP_START_TRIGGER || USE_WIFI_AP_STOP_TRIGGER || USE_WIFI_AP_START_LISTENERS

  if (this->has_sta()) {
#if defined(USE_WIFI_CONNECT_TRIGGER) || defined(USE_WIFI_DISCONNECT_TRIGGER)
    const bool connected = this->is_connected();
    if (connected != this->handled_connected_state_) {
      // Before the triggers, so a change that one of them makes is seen in the next loop
      this->handled_connected_state_ = connected;
#ifdef USE_WIFI_DISCONNECT_TRIGGER
      // Safe mode skips the setters, so the slots can be null
      if (!connected && this->on_disconnect_ != nullptr) {
        this->on_disconnect_();
      }
#endif
#ifdef USE_WIFI_CONNECT_TRIGGER
      if (connected && this->on_connect_ != nullptr) {
        this->on_connect_();
      }
#endif
    }
#endif  // USE_WIFI_CONNECT_TRIGGER || USE_WIFI_DISCONNECT_TRIGGER

    switch (this->state_) {
      case WIFI_COMPONENT_STATE_COOLDOWN: {
        this->status_set_warning(LOG_STR("waiting to reconnect"));
        // Freeze the cooldown while an upload runs over the AP
        if (this->ota_hold_()) {
          this->action_started_ = now;
          break;
        }
        // Credentials not tried yet: retry whatever the driver reports. The flag outlives an adapter restart,
        // which only lands back here, and start_connecting() clears it once they are tried
        if (this->skip_cooldown_next_cycle_) {
          ESP_LOGD(TAG, "Exiting cooldown early due to new WiFi credentials");
          this->retry_connect();
          break;
        }
        // Use longer cooldown when a portal/improv is active to avoid disrupting a user on the AP,
        // except before the scan that a portal or Improv without a list of networks waits for
        bool provisioning_scan_next = this->provisioning_needs_scan_ &&
                                      this->retry_phase_ == WiFiRetryPhase::RESTARTING_ADAPTER &&
                                      this->determine_next_phase_() == WiFiRetryPhase::SCAN_CONNECTING;
        bool long_cooldown = !provisioning_scan_next && this->is_provisioning_active_();
        uint32_t cooldown_duration = long_cooldown ? WIFI_COOLDOWN_WITH_AP_ACTIVE_MS : WIFI_COOLDOWN_DURATION_MS;
        if (now - this->action_started_ > cooldown_duration) {
          // After cooldown we either restarted the adapter because of
          // a failure, or something tried to connect over and over
          // so we entered cooldown. In both cases we call
          // check_connecting_finished to continue the state machine.
          this->check_connecting_finished(now);
        }
        break;
      }
      case WIFI_COMPONENT_STATE_STA_SCANNING: {
        this->status_set_warning(LOG_STR("scanning for networks"));
        this->check_scanning_finished(now);
        break;
      }
      case WIFI_COMPONENT_STATE_STA_CONNECTING: {
        this->status_set_warning(LOG_STR("associating to network"));
        this->check_connecting_finished(now);
        break;
      }

      case WIFI_COMPONENT_STATE_STA_CONNECTED: {
        // Use cached connected_ set unconditionally at the top of loop()
        if (!this->connected_) {
          ESP_LOGW(TAG, "Connection lost; reconnecting");
          this->state_ = WIFI_COMPONENT_STATE_STA_CONNECTING;
          this->retry_connect();
        } else {
          this->status_clear_warning();
          this->set_last_connected_(now);

#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
          // A driver-initiated roam (e.g. 802.11v BTM) re-associates without the
          // state machine ever leaving STA_CONNECTED, so the notification the
          // connected event marked pending would never be flushed by
          // check_connecting_finished(). Cheap when nothing is pending: the
          // method returns immediately on a single flag test.
          this->notify_connect_state_listeners_();
#endif

          // Post-connect roaming: check for better AP. A scan may have been started by an
          // explicit force_roam_check() even when post_connect_roaming_ is disabled, so the
          // scan must always be consumed here to avoid leaving roaming_state_ stuck.
          if (this->is_roaming_scan_active()) {
            if (this->scan_done_) {
              this->process_roaming_scan_();
            }
            // else: scan in progress, wait
          } else if (this->post_connect_roaming_ && this->roaming_state_ == RoamingState::IDLE &&
                     this->roaming_attempts_ < ROAMING_MAX_ATTEMPTS &&
                     now - this->roaming_last_check_ >= ROAMING_CHECK_INTERVAL && !this->roaming_suppressed_() &&
                     !this->ota_hold_()) {
            this->check_roaming_(now);
          }
        }
        break;
      }
      case WIFI_COMPONENT_STATE_AP:
#ifdef USE_WIFI_AP_EXCLUSIVE
        // The networks are not tried while the AP is up, so it pauses for
        // them once nobody has used it for a while. Without networks the AP
        // is all there is and stays.
        if (this->has_sta() && now - this->ap_changed_ > WIFI_AP_EXCLUSIVE_DWELL_MS &&
            (this->ap_clients_ == 0 || now - this->ap_changed_ > WIFI_AP_EXCLUSIVE_MAX_DWELL_MS))
          this->pause_exclusive_ap_();
        break;
#endif
      case WIFI_COMPONENT_STATE_OFF:
        break;
      case WIFI_COMPONENT_STATE_DISABLED:
        return;
    }

#if defined(USE_WIFI_AP) && !defined(USE_WIFI_AP_PERSISTENT)
    // Once the provisioning window has closed, don't bring up the fallback AP (or
    // the captive portal on it) - the device must stay unprovisionable until it is
    // power-cycled.
    if (this->has_ap() && !this->ap_setup_ && !this->is_provisioning_closed_()) {
      const uint32_t since_connected = now - this->last_connected_;
      if (this->ap_timeout_ != 0 &&
#ifdef USE_WIFI_AP_EXCLUSIVE
          // After a pause, or a start that failed, the networks get a full ap_timeout before the AP is tried again
          since_connected > this->ap_timeout_ && now - this->ap_changed_ > this->ap_timeout_
#else
          // Tried in whole ap_timeout slots after the last connection; after UINT8_MAX slots it is no longer tried
          this->ap_start_failures_ != UINT8_MAX && since_connected / this->ap_timeout_ > this->ap_start_failures_
#endif
      ) {
        ESP_LOGI(TAG, "Starting fallback AP");
#ifdef USE_WIFI_AP_EXCLUSIVE
        this->ap_changed_ = now;
#endif
        this->setup_ap_config_();
#ifndef USE_WIFI_AP_EXCLUSIVE
        if (!this->ap_setup_) {
          // Skip the next slot too, so at least a full ap_timeout passes wherever in its slot this try ran
          uint32_t slot = since_connected / this->ap_timeout_ + 1;
          this->ap_start_failures_ = slot < UINT8_MAX ? slot : UINT8_MAX;
        }
#endif
        this->start_ap_portal_();
      }
    }
#endif  // USE_WIFI_AP && !USE_WIFI_AP_PERSISTENT
#ifdef WIFI_AP_PORTAL_FOLLOWS_STA
    // The portal's DNS change drops the AP clients, so not during an upload
    if (this->ap_setup_ && !this->is_connected() && now - this->last_connected_ > WIFI_PORTAL_REOPEN_DELAY_MS &&
        !this->is_provisioning_closed_() && !this->is_ap_portal_active_() && !this->ota_hold_()) {
      this->start_ap_portal_();
    }
#endif

#ifdef USE_IMPROV_BLE
    if (improv_ble::global_improv_component != nullptr && !improv_ble::global_improv_component->is_active() &&
        !improv_ble::global_improv_component->should_start()) {
      if (now - this->last_connected_ > improv_ble::global_improv_component->get_wifi_timeout()) {
        if (this->wifi_mode_(true, {}))
          improv_ble::global_improv_component->start();
      }
    }
#endif

    if (this->reboot_timeout_ != 0 && now - this->last_connected_ > this->reboot_timeout_) {
      bool suppress = false;
#if defined(USE_WIFI_AP) && (defined(USE_RTL87XX) || defined(USE_LN882X))
      // The Realtek driver reports no stations and the Lightning one is unverified, so a running fallback AP
      // holds the reboot there as it always did
      suppress = this->ap_setup_;
#elif defined(USE_WIFI_AP)
      // A station on the fallback AP is using the device
      suppress = this->ap_setup_ && this->ap_clients_ != 0;
#endif
#ifdef USE_PROVISIONING
      // Don't reboot while a provisioning window is pending (device unprovisioned).
      // The device is legitimately waiting to be onboarded (Wi-Fi must come up
      // before the controller can set credentials), and an auto-reboot would reopen
      // the window without the deliberate power cycle / reset that is meant to be
      // required. Resumes normal reboot behavior once provisioned.
      suppress |= provisioning::global_provisioning_manager != nullptr &&
                  provisioning::global_provisioning_manager->window_pending();
#endif
      if (!suppress) {
        ESP_LOGE(TAG, "Can't connect; rebooting");
        App.reboot();
      }
    }
  }

#ifdef USE_WIFI_AP_PERSISTENT
  // The AP stays up next to the upstream, so it is started with any upstream; a start that failed is
  // tried again after ap_timeout. A bridge without a portal waits for a resolver to offer.
  if (!this->ap_setup_ && this->state_ != WIFI_COMPONENT_STATE_DISABLED &&
#if defined(USE_WIFI_AP_WISP) && !defined(USE_WIFI_AP_WISP_PORTAL)
      this->ap_dns_known_() &&
#endif
      (this->ap_changed_ == 0 || now - this->ap_changed_ > this->ap_timeout_)) {
    ESP_LOGI(TAG, "Starting AP");
    this->ap_changed_ = now;
    this->setup_ap_config_();
#ifdef WIFI_AP_PORTAL_FOLLOWS_STA
    // With a station the follows-station block serves the portal after its grace period
    if (!this->has_sta() && !this->is_provisioning_closed_()) {
      this->start_portal_scan_();  // as in start(), so credentials saved through the portal are tried
      this->start_ap_portal_();
    }
#endif
  }
#endif

#ifdef USE_WIFI_DPP
  // Without networks no cooldown starts the listen, so a failed or abandoned enrollment is listened for again
  // here, at most once per timeout
  if (!this->has_sta() && !this->dpp_listening_ && this->state_ != WIFI_COMPONENT_STATE_DISABLED &&
      now - this->dpp_listen_started_ > this->dpp_timeout_ && this->is_dpp_active_() && this->wifi_mode_(true, {})) {
    this->start_dpp_listen_(now);
  }
#endif

#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
  // Check if power save mode needs to be updated based on high-performance requests
  if (this->high_performance_semaphore_ != nullptr) {
    // Semaphore count directly represents active requests (starts at 0, increments on request)
    UBaseType_t semaphore_count = uxSemaphoreGetCount(this->high_performance_semaphore_);

    if (semaphore_count > 0 && !this->is_high_performance_mode_) {
      // Transition to high-performance mode (no power save)
      ESP_LOGV(TAG, "Switching to high-performance mode (%" PRIu32 " active %s)", (uint32_t) semaphore_count,
               semaphore_count == 1 ? LOG_STR_LITERAL("request") : LOG_STR_LITERAL("requests"));
      this->power_save_ = WIFI_POWER_SAVE_NONE;
      if (this->wifi_apply_power_save_()) {
        this->is_high_performance_mode_ = true;
      }
    } else if (semaphore_count == 0 && this->is_high_performance_mode_) {
      // Restore to configured power save mode
      ESP_LOGV(TAG, "Restoring power save mode to configured setting");
      this->power_save_ = this->configured_power_save_;
      if (this->wifi_apply_power_save_()) {
        this->is_high_performance_mode_ = false;
      }
    }
  }
#endif
}

WiFiComponent::WiFiComponent() { global_wifi_component = this; }

network::IPAddresses WiFiComponent::get_ip_addresses() {
  if (this->has_sta())
    return this->wifi_sta_ip_addresses();

#ifdef USE_WIFI_AP
  if (this->has_ap())
    return {this->wifi_soft_ap_ip()};
#endif  // USE_WIFI_AP

  return {};
}
network::IPAddress WiFiComponent::get_dns_address(int num) {
  if (this->has_sta())
    return this->wifi_dns_ip_(num);
  return {};
}

#ifdef USE_WIFI_AP
void WiFiComponent::setup_ap_config_() {
#ifdef USE_WIFI_AP_EXCLUSIVE
  // The radio cannot run both, so STA goes off while the AP is up.
  if (!this->wifi_mode_(false, true))
    return;
#else
  this->wifi_mode_({}, true);
#endif

  if (this->ap_setup_)
    return;

  if (this->ap_.ssid_.empty()) {
    // Build AP SSID from app name without heap allocation; WiFi SSID max is 32 bytes
    static constexpr size_t AP_SSID_MAX_LEN = 32;

    const auto &app_name = App.get_name();
    if (app_name.length() <= AP_SSID_MAX_LEN) {
      // Name fits, use directly
      this->ap_.set_ssid(app_name.c_str());
    } else {
      char ssid_buf[AP_SSID_MAX_LEN + 1];
      truncate_name_to(ssid_buf, sizeof(ssid_buf), app_name.c_str(), app_name.length(),
                       Application::is_name_add_mac_suffix_enabled() ? MAC_ADDRESS_SUFFIX_WITH_SEPARATOR_LEN : 0);
      this->ap_.set_ssid(ssid_buf);
    }
  }
  // Reset before the AP exists: afterwards only the platform's event path writes the counter
  this->ap_clients_ = 0;
  this->ap_setup_ = this->wifi_start_ap_(this->ap_);
  // The station path applied these in start(); without a station the radio only exists from here,
  // and credentials saved through the portal connect without another start()
  if (this->ap_setup_ && !this->has_sta())
    this->apply_radio_settings_();
#if defined(USE_WIFI_AP_EXCLUSIVE) || defined(USE_WIFI_AP_PERSISTENT)
  // A failed start must not leave the radio in AP mode: on an exclusive radio it would refuse
  // the STA attempts until the next try, and an AP that stays up would take clients it cannot serve.
  if (!this->ap_setup_)
    this->wifi_mode_({}, false);
#endif

  char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
  ESP_LOGCONFIG(TAG,
                "Setting up AP:\n"
                "  AP SSID: '%s'\n"
                "  AP Password: '%s'\n"
                "  IP Address: %s",
                this->ap_.ssid_.c_str(), this->ap_.password_.c_str(), this->wifi_soft_ap_ip().str_to(ip_buf));

#ifdef USE_WIFI_MANUAL_IP
  auto manual_ip = this->ap_.get_manual_ip();
  if (manual_ip.has_value()) {
    char static_ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
    char gateway_buf[network::IP_ADDRESS_BUFFER_SIZE];
    char subnet_buf[network::IP_ADDRESS_BUFFER_SIZE];
    ESP_LOGCONFIG(TAG,
                  "  AP Static IP: '%s'\n"
                  "  AP Gateway: '%s'\n"
                  "  AP Subnet: '%s'",
                  manual_ip->static_ip.str_to(static_ip_buf), manual_ip->gateway.str_to(gateway_buf),
                  manual_ip->subnet.str_to(subnet_buf));
  }
#endif

  // Where the AP runs on its own, the STA state machine also waits in this
  // state until the AP pauses.
  if (!this->has_sta() || (WIFI_AP_EXCLUSIVE && this->ap_setup_)) {
    this->state_ = WIFI_COMPONENT_STATE_AP;
  }
}

#ifdef USE_WIFI_AP_EXCLUSIVE
void WiFiComponent::pause_exclusive_ap_() {
  ESP_LOGI(TAG, "Pausing AP to try the networks");
  // Scanning and connecting turn STA back on.
  this->disable_ap_();
  this->ap_changed_ = App.get_loop_component_start_time();
  // A fresh connection cycle, as at boot, rather than resuming the one the
  // AP cut short.
  this->retry_phase_ = WiFiRetryPhase::INITIAL_CONNECT;
  this->num_retried_ = 0;
  this->start_initial_connection_();
}
#endif

void WiFiComponent::forget_ap_() {
#ifdef USE_WIFI_AP_WISP_PORTAL
  this->ap_offers_own_dns_ = false;                  // the AP goes down, so ending its portal rewrites nothing
  this->cancel_timeout(AP_DEAUTH_RETRY_TIMEOUT_ID);  // the next AP setup works out its clients' resolver itself
#endif
  this->end_ap_portal_();
  // The AP may come back later; its clients dropped with it without a disconnect event for each
  this->ap_setup_ = false;
  this->ap_clients_ = 0;
}

void WiFiComponent::disable_ap_() {
  this->forget_ap_();
  ESP_LOGD(TAG, "Disabling AP");
  this->wifi_mode_({}, false);
}

void WiFiComponent::set_ap(const WiFiAP &ap) {
  this->ap_ = ap;
  this->has_ap_ = true;
}
#endif  // USE_WIFI_AP

void WiFiComponent::add_sta(const WiFiAP &ap) { this->sta_.push_back(ap); }
void WiFiComponent::clear_sta() {
  // Clear roaming state - no more configured networks
  this->clear_roaming_state_();
  // StaticVector::clear() keeps the entries, so free their credentials here
  for (auto &ap : this->sta_)
    ap = WiFiAP{};
  this->sta_.clear();
  this->selected_sta_index_ = -1;
  // Held scan results stay for listing, but none belongs to a configured network now
  ScanResultsLock lock(this);
  for (auto &res : this->scan_result_)
    res.set_matches(false);
}
void WiFiComponent::set_sta(const WiFiAP &ap) {
  this->clear_sta();  // Also clears roaming state
  this->add_sta(ap);
  this->selected_sta_index_ = 0;
  this->connect_attempts_ = 0;
  // New credentials end the next cooldown early; start_connecting() clears this once they are tried
  this->skip_cooldown_next_cycle_ = true;
#ifdef USE_WIFI_LEASE_CACHE
  // Index 0 is a different network now, so its cached lease must not be re-applied
  this->clear_lease_settings_();
#endif
}
RAMUniquePtr<WiFiComponent::NetworkList> WiFiComponent::begin_configure() {
  RAMUniquePtr<NetworkList> old_networks;
  if (!this->configuring_)
    old_networks = RAMAllocator<NetworkList>().make_unique(this->sta_);
  if (old_networks == nullptr) {
    ESP_LOGW(TAG, "wifi.configure not started: %s",
             this->configuring_ ? LOG_STR_LITERAL("another one is running") : LOG_STR_LITERAL("out of memory"));
  } else {
    this->configuring_ = true;
  }
  return old_networks;
}
void WiFiComponent::set_networks(const NetworkList &networks) {
  this->set_sta({});  // Resets what belonged to the old networks
  this->sta_ = networks;
  this->selected_sta_index_ = -1;
}

WiFiAP WiFiComponent::build_params_for_current_phase_() {
  const WiFiAP *config = this->get_selected_sta_();
  if (config == nullptr) {
    ESP_LOGE(TAG, "No valid network config (selected_sta_index_=%d, sta_.size()=%zu)",
             static_cast<int>(this->selected_sta_index_), this->sta_.size());
    // Return empty params - caller should handle this gracefully
    return WiFiAP();
  }

  WiFiAP params = *config;

  switch (this->retry_phase_) {
    case WiFiRetryPhase::INITIAL_CONNECT:
#ifdef USE_WIFI_FAST_CONNECT
    case WiFiRetryPhase::FAST_CONNECT_CYCLING_APS:
#endif
      // Fast connect phases: use config-only (no scan results)
      // BSSID/channel from config if user specified them, otherwise empty
      break;

    case WiFiRetryPhase::EXPLICIT_HIDDEN:
    case WiFiRetryPhase::RETRY_HIDDEN:
      // Probe every channel in case the AP moved, but keep a pinned BSSID
      params.clear_channel();
      break;

    case WiFiRetryPhase::SCAN_CONNECTING:
      // Scan-based phase: always use best scan result (index 0 - highest priority after sorting)
      if (!this->scan_result_.empty()) {
        apply_scan_result_to_params(params, this->scan_result_[0]);
      }
      break;

    case WiFiRetryPhase::RESTARTING_ADAPTER:
      // Should not be building params during restart
      break;
  }

  return params;
}

WiFiAP WiFiComponent::get_sta() const {
  const WiFiAP *config = this->get_selected_sta_();
  return config ? *config : WiFiAP{};
}
void WiFiComponent::save_wifi_sta(const std::string &ssid, const std::string &password) {
  this->save_wifi_sta(ssid.c_str(), password.c_str());
}
void WiFiComponent::store_wifi_sta(const char *ssid, const char *password) {
  SavedWifiSettings save{};  // zero-initialized - all bytes set to \0, guaranteeing null termination
  strncpy(save.ssid, ssid, sizeof(save.ssid) - 1);              // max 32 chars, byte 32 remains \0
  strncpy(save.password, password, sizeof(save.password) - 1);  // max 64 chars, byte 64 remains \0
  // ensure it's written immediately
  if (!this->pref_.save(&save) || !this->pref_.sync()) {
    ESP_LOGW(TAG, "Saving the network failed");
  }
}
void WiFiComponent::save_wifi_sta(const char *ssid, const char *password) {
  this->store_wifi_sta(ssid, password);

  WiFiAP sta{};
  sta.set_ssid(ssid);
  sta.set_password(password);
  // No retry here: a captive portal save runs in lwIP's context on the ESP8266, where retry_connect() yields and
  // panics. set_sta() flags the credentials and loop() tries them
  this->set_sta(sta);
#ifdef USE_WIFI_AP_EXCLUSIVE
  // The AP pauses for the new credentials once its answer is out, and the STA state machine picks them up
  if (this->ap_setup_) {
    this->set_timeout(AP_HANDOVER_TIMEOUT_ID, WIFI_AP_EXCLUSIVE_HANDOVER_MS, [this]() {
      if (this->ap_setup_)
        this->pause_exclusive_ap_();
    });
  }
#endif
}

void WiFiComponent::start_connecting(const WiFiAP &ap) {
  // Log connection attempt at INFO level with priority
  char bssid_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  int8_t priority = 0;

  if (ap.has_bssid()) {
    format_mac_addr_upper(ap.get_bssid().data(), bssid_s);
    priority = this->get_sta_priority(ap.get_bssid());
  }

  ESP_LOGI(TAG,
           "Connecting to " LOG_SECRET("'%s'") " " LOG_SECRET("(%s)") " (priority %d, attempt %u/%u in phase %s)...",
           ap.ssid_.c_str(), ap.has_bssid() ? bssid_s : LOG_STR_LITERAL("any"), priority, this->num_retried_ + 1,
           get_max_retries_for_phase(this->retry_phase_), LOG_STR_ARG(retry_phase_to_log_string(this->retry_phase_)));

#ifdef ESPHOME_LOG_HAS_VERBOSE
  ESP_LOGV(TAG,
           "Connection Params:\n"
           "  SSID: '%s'",
           ap.ssid_.c_str());
  if (ap.has_bssid()) {
    ESP_LOGV(TAG, "  BSSID: %s", bssid_s);
  } else {
    ESP_LOGV(TAG, "  BSSID: Not Set");
  }

#ifdef USE_WIFI_WPA2_EAP
  const auto &eap_opt = ap.get_eap();
  if (eap_opt.has_value()) {
    const EAPAuth &eap_config = *eap_opt;
    // clang-format off
    ESP_LOGV(
        TAG,
        "  WPA2 Enterprise authentication configured:\n"
        "    Identity: " LOG_SECRET("'%s'") "\n"
        "    Username: " LOG_SECRET("'%s'") "\n"
        "    Password: " LOG_SECRET("'%s'"),
        eap_config.identity.c_str(), eap_config.username.c_str(), eap_config.password.c_str());
    // clang-format on
#if defined(USE_ESP32) && defined(USE_WIFI_WPA2_EAP) && ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    ESP_LOGV(TAG, "    TTLS Phase 2: " LOG_SECRET("'%s'"), eap_phase2_to_str(eap_config.ttls_phase_2));
#endif
    bool ca_cert_present = eap_config.ca_cert != nullptr && strlen(eap_config.ca_cert);
    bool client_cert_present = eap_config.client_cert != nullptr && strlen(eap_config.client_cert);
    bool client_key_present = eap_config.client_key != nullptr && strlen(eap_config.client_key);
    ESP_LOGV(TAG,
             "    CA Cert:     %s\n"
             "    Client Cert: %s\n"
             "    Client Key:  %s",
             ca_cert_present ? LOG_STR_LITERAL("present") : LOG_STR_LITERAL("not present"),
             client_cert_present ? LOG_STR_LITERAL("present") : LOG_STR_LITERAL("not present"),
             client_key_present ? LOG_STR_LITERAL("present") : LOG_STR_LITERAL("not present"));
  } else {
#endif
    ESP_LOGV(TAG, "  Password: " LOG_SECRET("'%s'"), ap.password_.c_str());
#ifdef USE_WIFI_WPA2_EAP
  }
#endif
  if (ap.has_channel()) {
    ESP_LOGV(TAG, "  Channel: %u", ap.get_channel());
  } else {
    ESP_LOGV(TAG, "  Channel not set");
  }
#ifdef USE_WIFI_MANUAL_IP
  if (const auto m = ap.get_manual_ip(); m.has_value()) {
    char static_ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
    char gateway_buf[network::IP_ADDRESS_BUFFER_SIZE];
    char subnet_buf[network::IP_ADDRESS_BUFFER_SIZE];
    char dns1_buf[network::IP_ADDRESS_BUFFER_SIZE];
    char dns2_buf[network::IP_ADDRESS_BUFFER_SIZE];
    ESP_LOGV(TAG, "  Manual IP: Static IP=%s Gateway=%s Subnet=%s DNS1=%s DNS2=%s", m->static_ip.str_to(static_ip_buf),
             m->gateway.str_to(gateway_buf), m->subnet.str_to(subnet_buf), m->dns1.str_to(dns1_buf),
             m->dns2.str_to(dns2_buf));
  } else
#endif
  {
    ESP_LOGV(TAG, "  Using DHCP IP");
  }
  ESP_LOGV(TAG, "  Hidden: %s", YESNO(ap.get_hidden()));
#endif

  // Clear any stale error from previous connection attempt.
  // This is the canonical location for clearing the flag since all connection
  // attempts go through start_connecting(). restart_adapter() also clears it, as it
  // enters COOLDOWN without calling start_connecting(), and ESP8266 clears it again
  // after wifi_station_connect(), as the attempt it replaces reports its failure before then.
  this->error_from_callback_ = false;
  // Every attempt passes through here, so the credentials set_sta() flagged are tried now
  this->skip_cooldown_next_cycle_ = false;

  if (!this->wifi_sta_connect_(ap)) {
    ESP_LOGE(TAG, "wifi_sta_connect_ failed");
    // Enter cooldown to allow WiFi hardware to stabilize
    // (immediate failure suggests hardware not ready, different from connection timeout)
    this->start_cooldown_();
    return;
  }
  this->state_ = WIFI_COMPONENT_STATE_STA_CONNECTING;
  // The previous connection is given up now; its disconnect event, which also does this, can come later
  this->update_connected_state_();
  this->action_started_ = millis();
  // Not counted when the join fails to start: a connected Realtek device refuses the first one at once
  if (this->connect_attempts_ != UINT8_MAX)
    this->connect_attempts_++;
}

void WiFiComponent::start_cooldown_() {
  this->state_ = WIFI_COMPONENT_STATE_COOLDOWN;
  this->action_started_ = millis();
#ifdef USE_WIFI_DPP
  // The cooldown is the configurator's window; the attempt that ends it stops the listen again
  if (!this->dpp_listening_ && this->is_dpp_active_() && this->wifi_mode_(true, {}))
    this->start_dpp_listen_(this->action_started_);
#endif
}

const LogString *get_signal_bars(int8_t rssi) {
  // LOWER ONE QUARTER BLOCK
  // Unicode: U+2582, UTF-8: E2 96 82
  // LOWER HALF BLOCK
  // Unicode: U+2584, UTF-8: E2 96 84
  // LOWER THREE QUARTERS BLOCK
  // Unicode: U+2586, UTF-8: E2 96 86
  // FULL BLOCK
  // Unicode: U+2588, UTF-8: E2 96 88
  if (rssi >= -50) {
    return LOG_STR("\033[0;32m"  // green
                   "\xe2\x96\x82"
                   "\xe2\x96\x84"
                   "\xe2\x96\x86"
                   "\xe2\x96\x88"
                   "\033[0m");
  } else if (rssi >= -65) {
    return LOG_STR("\033[0;33m"  // yellow
                   "\xe2\x96\x82"
                   "\xe2\x96\x84"
                   "\xe2\x96\x86"
                   "\033[0;37m"
                   "\xe2\x96\x88"
                   "\033[0m");
  } else if (rssi >= -85) {
    return LOG_STR("\033[0;33m"  // yellow
                   "\xe2\x96\x82"
                   "\xe2\x96\x84"
                   "\033[0;37m"
                   "\xe2\x96\x86"
                   "\xe2\x96\x88"
                   "\033[0m");
  } else {
    return LOG_STR("\033[0;31m"  // red
                   "\xe2\x96\x82"
                   "\033[0;37m"
                   "\xe2\x96\x84"
                   "\xe2\x96\x86"
                   "\xe2\x96\x88"
                   "\033[0m");
  }
}

void WiFiComponent::print_connect_params_() {
  bssid_t bssid = wifi_bssid();
  char bssid_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  format_mac_addr_upper(bssid.data(), bssid_s);
  // Use stack buffers for IP address formatting to avoid heap allocations
  char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
  for (auto &ip : wifi_sta_ip_addresses()) {
    if (ip.is_set()) {
      ESP_LOGCONFIG(TAG, "  IP Address: %s", ip.str_to(ip_buf));
    }
  }
  int8_t rssi = wifi_rssi();
  // Use stack buffers for SSID and all IP addresses to avoid heap allocations
  char ssid_buf[SSID_BUFFER_SIZE];
  char subnet_buf[network::IP_ADDRESS_BUFFER_SIZE];
  char gateway_buf[network::IP_ADDRESS_BUFFER_SIZE];
  char dns1_buf[network::IP_ADDRESS_BUFFER_SIZE];
  char dns2_buf[network::IP_ADDRESS_BUFFER_SIZE];
  // clang-format off
  ESP_LOGCONFIG(TAG,
                "  SSID: " LOG_SECRET("'%s'") "\n"
                "  BSSID: " LOG_SECRET("%s") "\n"
                "  Hostname: '%s'\n"
                "  Signal strength: %d dB %s\n"
                "  Channel: %" PRId32 "\n"
                "  Subnet: %s\n"
                "  Gateway: %s\n"
                "  DNS1: %s\n"
                "  DNS2: %s",
                wifi_ssid_to(ssid_buf), bssid_s, App.get_name().c_str(), rssi, LOG_STR_ARG(get_signal_bars(rssi)),
                get_wifi_channel(), wifi_subnet_mask_().str_to(subnet_buf), wifi_gateway_ip_().str_to(gateway_buf),
                wifi_dns_ip_(0).str_to(dns1_buf), wifi_dns_ip_(1).str_to(dns2_buf));
  // clang-format on
#ifdef ESPHOME_LOG_HAS_VERBOSE
  if (const WiFiAP *config = this->get_selected_sta_(); config && config->has_bssid()) {
    ESP_LOGV(TAG, "  Priority: %d", this->get_sta_priority(config->get_bssid()));
  }
#endif
#ifdef USE_WIFI_11KV_SUPPORT
  ESP_LOGCONFIG(TAG,
                "  BTM: %s\n"
                "  RRM: %s",
                this->btm_ ? LOG_STR_LITERAL("enabled") : LOG_STR_LITERAL("disabled"),
                this->rrm_ ? LOG_STR_LITERAL("enabled") : LOG_STR_LITERAL("disabled"));
#endif
}

void WiFiComponent::enable() {
  if (this->state_ != WIFI_COMPONENT_STATE_DISABLED)
    return;

  ESP_LOGD(TAG, "Enabling");
  this->state_ = WIFI_COMPONENT_STATE_OFF;
#ifdef USE_ESP32
  // Idempotent — only allocates DMA buffers + netifs on the first call. After this,
  // start() can safely run.
  this->wifi_lazy_init_();
#endif
#if defined(USE_ESP8266) && defined(USE_ESPNOW)
  // Stop the hidden soft-AP ESP-NOW ran while Wi-Fi was off, and give the SDK time to finish. Joining with it still up
  // can time out every handshake until a reboot.
  this->wifi_mode_(false, false);
  delay(10);
#endif
  this->start();
}

void WiFiComponent::disable() {
  if (this->state_ == WIFI_COMPONENT_STATE_DISABLED)
    return;

  ESP_LOGD(TAG, "Disabling");
  this->state_ = WIFI_COMPONENT_STATE_DISABLED;
  this->clear_roaming_state_();  // the end of a running scan is no longer handled
#ifdef USE_WIFI_LEASE_CACHE
  this->cancel_timeout(LEASE_RENEW_TIMEOUT_ID);
#endif
#ifdef USE_BK72XX
  this->cancel_timeout(POWER_SAVE_APPLY_TIMEOUT_ID);
#endif
#ifdef USE_WIFI_DPP
  this->stop_dpp_listen_();
#endif
  this->wifi_disconnect_();
#ifdef USE_WIFI_AP
  // The AP goes down with the radio; enable() has to configure it, and its portal, again
  this->forget_ap_();
#endif
  this->wifi_mode_(false, false);
  // The connection ends now; the driver's disconnect event can come later
  this->connected_ = false;
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
  this->notify_disconnect_state_listeners_();  // disabling while not associated posts no disconnect event
#endif
#ifdef USE_WIFI_AP_PERSISTENT
  this->ap_changed_ = 0;  // at once, not after ap_timeout
#endif
}

void WiFiComponent::start_scanning() {
  this->action_started_ = millis();
  ESP_LOGD(TAG, "Starting scan");
  // A connect scan replaces a roaming scan, which only looks for the current network
  if (this->is_roaming_scan_active())
    this->roaming_state_ = RoamingState::IDLE;
  // The retry logic would take the networks missing from its results for hidden ones
  if (this->is_scan_driver_filtered_() && this->sta_.size() > 1)
    this->release_scan_results_();
  this->scan_retry_slot_ = 1;
  if (this->wifi_scan_start_(this->passive_scan_)) {
    this->scan_retry_slot_ = 0;
    this->provisioning_needs_scan_ = false;
  }
  this->state_ = WIFI_COMPONENT_STATE_STA_SCANNING;
}

bool WiFiComponent::is_scanning() const {
  if (this->state_ != WIFI_COMPONENT_STATE_STA_SCANNING)
    return false;
  if (this->has_sta())
    return true;
  // Without a stored network the state stays on scanning after the scan ends, and nothing times out a lost scan
  return !this->scan_done_ && this->scan_retry_slot_ == 0 && millis() - this->action_started_ <= WIFI_SCAN_TIMEOUT_MS;
}

/// Comparator for WiFi scan result sorting - determines which network should be tried first
/// Returns true if 'a' should be placed before 'b' in the sorted order (a is "better" than b)
///
/// Sorting logic (in priority order):
/// 1. Matching networks always ranked before non-matching networks
/// 2. For matching networks: Priority first (CRITICAL - tracks failure history)
/// 3. RSSI as tiebreaker for equal priority or non-matching networks
///
/// WHY PRIORITY MUST BE CHECKED FIRST:
/// The priority field tracks connection failure history via priority degradation:
/// - Initial priority: 0.0 (from config or default)
/// - Each connection failure: priority goes down (becomes -1.0, -2.0, -3.0, etc.)
/// - Failed BSSIDs sorted lower → naturally try different BSSID on next scan
///
/// This enables automatic BSSID cycling for various real-world failure scenarios:
/// - Crashed/hung AP (visible but not responding)
/// - Misconfigured mesh node (accepts auth but no DHCP/routing)
/// - Capacity limits (AP refuses new clients)
/// - Rogue AP (same SSID, wrong password or malicious)
/// - Intermittent hardware issues (flaky radio, overheating)
///
/// Example mesh network: 3 APs with same SSID "home", all at priority 0.0 initially
/// - Try strongest BSSID A (sorted by RSSI) → fails → priority A becomes -1.0
/// - Next scan: BSSID B and C (priority 0.0) sorted BEFORE A (priority -1.0)
/// - Try next strongest BSSID B → succeeds or fails and gets deprioritized
/// - System naturally cycles through all BSSIDs via priority degradation
/// - Eventually finds working AP or tries all options before restarting adapter
///
/// If we checked RSSI first (Bug in PR #9963):
/// - Same failed BSSID would keep being selected if it has strongest signal
/// - Device stuck connecting to crashed AP with -30dBm while working AP at -50dBm ignored
/// - Priority degradation would be useless
/// - Mesh networks would never recover from single AP failure
[[nodiscard]] inline static bool wifi_scan_result_is_better(const WiFiScanResult &a, const WiFiScanResult &b) {
  // Matching networks always come before non-matching
  if (a.get_matches() && !b.get_matches())
    return true;
  if (!a.get_matches() && b.get_matches())
    return false;

  // Both matching: check priority first (tracks connection failures via priority degradation)
  // Priority is decreased when a BSSID fails to connect, so lower priority = previously failed
  if (a.get_matches() && b.get_matches() && a.get_priority() != b.get_priority()) {
    return a.get_priority() > b.get_priority();
  }

  // Use RSSI as tiebreaker (for equal-priority matching networks or all non-matching networks)
  return a.get_rssi() > b.get_rssi();
}

// Helper function for insertion sort of WiFi scan results
// Using insertion sort instead of std::stable_sort saves flash memory
// by avoiding template instantiations (std::rotate, std::stable_sort, lambdas)
// IMPORTANT: This sort is stable (preserves relative order of equal elements)
//
// Uses raw memcpy instead of copy assignment to avoid CompactString's
// destructor/constructor overhead (heap delete[]/new[] for long SSIDs).
// Copy assignment calls ~CompactString() then placement-new for every shift,
// which means delete[]/new[] per shift for heap-allocated SSIDs. With 70+
// networks (e.g., captive portal showing full scan results), this caused
// event loop blocking from hundreds of heap operations in a tight loop.
//
// This is safe because we're permuting elements within the same array —
// each slot is overwritten exactly once, so no ownership duplication occurs.
// All members of WiFiScanResult are either trivially copyable (bssid, channel,
// rssi, priority, flags) or CompactString, which stores either inline data or
// a heap pointer — never a self-referential pointer (unlike std::string's SSO
// on some implementations). This was not possible before PR#13472 replaced
// std::string with CompactString, since std::string's internal layout is
// implementation-defined and may use self-referential pointers.
//
// TODO: If C++ standardizes std::trivially_relocatable, add the assertion for
// WiFiScanResult/CompactString here to formally express the memcpy safety guarantee.
template<typename VectorType> static void insertion_sort_scan_results(VectorType &results) {
  // memcpy-based sort requires no self-referential pointers or virtual dispatch.
  // These static_asserts guard the assumptions. If any fire, the memcpy sort
  // must be reviewed for safety before updating the expected values.
  //
  // No vtable pointers (memcpy would corrupt vptr)
  static_assert(!std::is_polymorphic<WiFiScanResult>::value, "WiFiScanResult must not have vtable");
  static_assert(!std::is_polymorphic<CompactString>::value, "CompactString must not have vtable");
  // Standard layout ensures predictable memory layout with no virtual bases
  // and no mixed-access-specifier reordering
  static_assert(std::is_standard_layout<WiFiScanResult>::value, "WiFiScanResult must be standard layout");
  static_assert(std::is_standard_layout<CompactString>::value, "CompactString must be standard layout");
  // Size checks catch added/removed fields that may need safety review
  static_assert(sizeof(WiFiScanResult) == 32, "WiFiScanResult size changed - verify memcpy sort is still safe");
  static_assert(sizeof(CompactString) == 20, "CompactString size changed - verify memcpy sort is still safe");
  // Alignment must match for reinterpret_cast of key_buf to be valid
  static_assert(alignof(WiFiScanResult) <= alignof(std::max_align_t), "WiFiScanResult alignment exceeds max_align_t");
  const size_t size = results.size();
  constexpr size_t elem_size = sizeof(WiFiScanResult);
  // Suppress warnings for intentional memcpy on non-trivially-copyable type.
  // Safety is guaranteed by the static_asserts above and the permutation invariant.
  // NOLINTNEXTLINE(bugprone-undefined-memory-manipulation)
  auto *memcpy_fn = &memcpy;
  for (size_t i = 1; i < size; i++) {
    alignas(WiFiScanResult) uint8_t key_buf[elem_size];
    memcpy_fn(key_buf, &results[i], elem_size);
    const auto &key = *reinterpret_cast<const WiFiScanResult *>(key_buf);
    int32_t j = i - 1;

    // Move elements that are worse than key to the right
    // For stability, we only move if key is strictly better than results[j]
    while (j >= 0 && wifi_scan_result_is_better(key, results[j])) {
      memcpy_fn(&results[j + 1], &results[j], elem_size);
      j--;
    }
    memcpy_fn(&results[j + 1], key_buf, elem_size);
  }
}

// Helper function to log matching scan results - marked noinline to prevent re-inlining into loop
//
// IMPORTANT: This function deliberately uses a SINGLE log call to minimize blocking.
// In environments with many matching networks (e.g., 18+ mesh APs), multiple log calls
// per network would block the main loop for an unacceptable duration. Each log call
// has overhead from UART transmission, so combining INFO+DEBUG into one line halves
// the blocking time. Do NOT split this into separate ESP_LOGI/ESP_LOGD calls.
__attribute__((noinline)) static void log_scan_result(const WiFiScanResult &res) {
  char bssid_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  auto bssid = res.get_bssid();
  format_mac_addr_upper(bssid.data(), bssid_s);

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  // Single combined log line with all details when DEBUG enabled
  ESP_LOGI(TAG, "- '%s' %s" LOG_SECRET("(%s) ") "%s Ch:%2u %3ddB P:%d", res.get_ssid().c_str(),
           res.get_is_hidden() ? LOG_STR_LITERAL("(HIDDEN) ") : LOG_STR_LITERAL(""), bssid_s,
           LOG_STR_ARG(get_signal_bars(res.get_rssi())), res.get_channel(), res.get_rssi(), res.get_priority());
#else
  ESP_LOGI(TAG, "- '%s' %s" LOG_SECRET("(%s) ") "%s", res.get_ssid().c_str(),
           res.get_is_hidden() ? LOG_STR_LITERAL("(HIDDEN) ") : LOG_STR_LITERAL(""), bssid_s,
           LOG_STR_ARG(get_signal_bars(res.get_rssi())));
#endif
}

void WiFiComponent::check_scanning_finished(uint32_t now) {
  if (!this->scan_done_) {
    // Signed: a trigger earlier in this loop pass can start the scan after now
    const int32_t elapsed = static_cast<int32_t>(now - this->action_started_);
    if (elapsed > static_cast<int32_t>(WIFI_SCAN_TIMEOUT_MS)) {
      ESP_LOGE(TAG, "Scan timeout");
      // It brought nothing for the portal or Improv to list either
      this->provisioning_needs_scan_ = this->is_network_list_provisioning_active_();
      this->retry_connect();
    } else if (this->scan_retry_slot_ != 0 &&
               elapsed >= static_cast<int32_t>(this->scan_retry_slot_ * WIFI_SCAN_RETRY_INTERVAL_MS) &&
               !this->ota_hold_()) {
      // The next ask is at the next whole interval, never in a burst after a pause such as an OTA upload
      this->scan_retry_slot_ = elapsed / WIFI_SCAN_RETRY_INTERVAL_MS + 1;
      if (this->wifi_scan_start_(this->passive_scan_)) {
        ESP_LOGD(TAG, "Scan started, refused for %" PRId32 " ms", elapsed);
        this->scan_retry_slot_ = 0;
        this->provisioning_needs_scan_ = false;
        this->action_started_ = now;  // the scan gets its whole timeout
      }
    }
    return;
  }
  // Keep the results until the upload ends
  if (this->ota_hold_())
    return;
  this->scan_done_ = false;
  if ((this->provisioning_needs_scan_ && this->scan_result_.empty()) ||
      (this->is_scan_driver_filtered_() && (this->sta_.size() > 1 || this->needs_full_scan_results_()))) {
    // Left over from a roaming scan, cut off by the AP, or the portal or provisioning started meanwhile: the other
    // networks are missing
    this->start_scanning();
    return;
  }
  this->provisioning_needs_scan_ = false;
  this->retry_hidden_mode_ = RetryHiddenMode::SCAN_BASED;

  if (this->scan_result_.empty()) {
    ESP_LOGW(TAG, "No networks found");
    this->retry_connect();
    return;
  }

  ESP_LOGD(TAG, "Found networks:");
  {
    ScanResultsLock lock(this);
    for (auto &res : this->scan_result_) {
      for (auto &ap : this->sta_) {
        if (res.matches(ap)) {
          res.set_matches(true);
          // Cache priority lookup - do single search instead of 2 separate searches
          const bssid_t &bssid = res.get_bssid();
          if (!this->has_sta_priority(bssid)) {
            this->set_sta_priority(bssid, ap.get_priority());
          }
          res.set_priority(this->get_sta_priority(bssid));
          break;
        }
      }
    }

    // Sort scan results using insertion sort for better memory efficiency
    insertion_sort_scan_results(this->scan_result_);
  }

  // Log matching networks (non-matching already logged at VERBOSE in scan callback)
  for (auto &res : this->scan_result_) {
    if (res.get_matches()) {
      log_scan_result(res);
    }
  }

  // SYNCHRONIZATION POINT: Establish link between scan_result_[0] and selected_sta_index_
  // After sorting, scan_result_[0] contains the best network. Now find which sta_[i] config
  // matches that network and record it in selected_sta_index_. This keeps the two indices
  // synchronized so build_params_for_current_phase_() can safely use both to build connection parameters.
  const WiFiScanResult &scan_res = this->scan_result_[0];
  bool found_match = false;
  if (scan_res.get_matches()) {
    for (size_t i = 0; i < this->sta_.size(); i++) {
      if (scan_res.matches(this->sta_[i])) {
        // Safe cast: sta_.size() limited to MAX_WIFI_NETWORKS (127) in __init__.py validation
        // No overflow check needed - YAML validation prevents >127 networks
        this->selected_sta_index_ = static_cast<int8_t>(i);  // Links scan_result_[0] with sta_[i]
        found_match = true;
        break;
      }
    }
  }

  if (!found_match) {
    ESP_LOGW(TAG, "No matching network found");
    // No scan results matched our configured networks - transition directly to hidden mode
    this->transition_to_phase_(WiFiRetryPhase::RETRY_HIDDEN);
    // No hidden network left: retry now instead of waiting out the scan timeout. With
    // selected_sta_index_ at -1, retry_connect() penalizes no BSSID.
    if (this->selected_sta_index_ == -1) {
      this->retry_connect();
      return;
    }
    // Now start connection attempt in hidden mode
  } else if (this->transition_to_phase_(WiFiRetryPhase::SCAN_CONNECTING)) {
    return;  // scan started, wait for next loop iteration
  }

  yield();

  WiFiAP params = this->build_params_for_current_phase_();
  // Ensure we're in SCAN_CONNECTING phase when connecting with scan results
  // (needed when scan was started directly without transition_to_phase_, e.g., initial scan)
  this->start_connecting(params);
}

void WiFiComponent::dump_config() {
  char mac_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  ESP_LOGCONFIG(TAG,
                "WiFi:\n"
                "  Local MAC: %s\n"
                "  Connected: %s",
                get_mac_address_pretty_into_buffer(mac_s), YESNO(this->is_connected()));
  if (this->is_disabled()) {
    ESP_LOGCONFIG(TAG, "  Disabled");
    return;
  }
#ifdef USE_WIFI_DPP
  ESP_LOGCONFIG(TAG,
                "  DPP channels: %s\n"
                "  DPP timeout: %" PRIu32 " ms",
                this->dpp_channels_, this->dpp_timeout_);
#endif
#if defined(USE_ESP32) && defined(SOC_WIFI_SUPPORT_5G)
  const char *band_mode_s;
  switch (this->band_mode_) {
    case WIFI_BAND_MODE_2G_ONLY:
      band_mode_s = "2.4GHz";
      break;
    case WIFI_BAND_MODE_5G_ONLY:
      band_mode_s = "5GHz";
      break;
    case WIFI_BAND_MODE_AUTO:
    default:
      band_mode_s = "Auto";
      break;
  }
  ESP_LOGCONFIG(TAG, "  Band Mode: %s", band_mode_s);
#endif
#ifdef USE_WIFI_PHY_MODE
  ESP_LOGCONFIG(TAG, "  PHY Mode: %s", LOG_STR_ARG(phy_mode_to_log_string(this->phy_mode_)));
#endif
  if (this->is_connected()) {
    this->print_connect_params_();
  }
}

void WiFiComponent::check_connecting_finished(uint32_t now) {
  auto status = this->wifi_sta_connect_status_();

  if (status == WiFiSTAConnectStatus::CONNECTED) {
    char ssid_buf[SSID_BUFFER_SIZE];
    if (wifi_ssid_to(ssid_buf)[0] == '\0') {
      ESP_LOGW(TAG, "Connection incomplete");
      this->retry_connect();
      return;
    }

    ESP_LOGI(TAG, "Connected");
    // Warn if we had to retry with hidden network mode for a network that's not marked hidden
    // Only warn if we actually connected without scan data (SSID only), not if scan succeeded on retry
    if (const WiFiAP *config = this->get_selected_sta_(); this->retry_phase_ == WiFiRetryPhase::RETRY_HIDDEN &&
                                                          config && !config->get_hidden() &&
                                                          this->scan_result_.empty()) {
      ESP_LOGW(TAG, LOG_SECRET("'%s'") " should be marked hidden", config->ssid_.c_str());
    }
    // Reset to initial phase on successful connection (don't log transition, just reset state)
    this->retry_phase_ = WiFiRetryPhase::INITIAL_CONNECT;
    this->num_retried_ = 0;
#ifdef WIFI_AP_HAS_PORTAL
    if (this->has_ap()) {
#ifdef USE_WIFI_AP_PERSISTENT
      this->end_ap_portal_();  // the AP stays up for its clients
#else
      this->disable_ap_();
#endif
    }
#endif
#ifdef USE_WIFI_DPP
    this->stop_dpp_listen_();
#endif
#ifdef USE_IMPROV_BLE
    if (this->is_improv_ble_active_()) {
      improv_ble::global_improv_component->stop();
    }
#endif

    // The fallback and reboot checks later in this pass must see the connection, not the old timestamp
    this->set_last_connected_(now);
    this->state_ = WIFI_COMPONENT_STATE_STA_CONNECTED;
    // Refresh is_connected() cache; loop()'s refresh ran before this transition.
    this->update_connected_state_();

#ifdef USE_BK72XX
    // start() applies power save before the interface is up, which Beken ignores.
    // Wait for the connection to settle, to prevent the extra DTIM request from hanging the Beken WiFi stack.
    if (this->power_save_ != WIFI_POWER_SAVE_NONE) {
      this->set_timeout(POWER_SAVE_APPLY_TIMEOUT_ID, 5000, [this]() {
        if (this->is_connected() && !this->wifi_apply_power_save_()) {
          ESP_LOGV(TAG, "Setting Power Save Option failed");
        }
      });
    }
#endif
    this->num_retried_ = 0;
    this->print_connect_params_();

    // Reset roaming state on successful connection
    this->roaming_last_check_ = now;
    // Only preserve attempts if reconnecting after a failed roam attempt
    // This prevents ping-pong between APs when a roam target is unreachable
    if (this->roaming_state_ == RoamingState::CONNECTING) {
      // Successful roam to better AP on first try - reset attempts so we can roam again later
      ESP_LOGD(TAG, "Roam successful");
      this->roaming_attempts_ = 0;
    } else if (this->roaming_state_ == RoamingState::RECONNECTING) {
      // Check if we ended up on the roam target despite needing a retry
      // (e.g., first connect failed but scan-based retry found and connected to the same better AP)
      bssid_t current_bssid = this->wifi_bssid();
      if (this->roaming_target_bssid_ != bssid_t{} && current_bssid == this->roaming_target_bssid_) {
        char bssid_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
        format_mac_addr_upper(current_bssid.data(), bssid_buf);
        ESP_LOGD(TAG, "Roam successful (via retry, attempt %u/%u) to %s", this->roaming_attempts_, ROAMING_MAX_ATTEMPTS,
                 bssid_buf);
        this->roaming_attempts_ = 0;
      } else if (this->roaming_target_bssid_ != bssid_t{}) {
        // Failed roam to specific target, reconnected to different AP - keep attempts to prevent ping-pong
        ESP_LOGD(TAG, "Reconnected after failed roam (attempt %u/%u)", this->roaming_attempts_, ROAMING_MAX_ATTEMPTS);
      } else {
        // Reconnected after scan-induced disconnect (no roam target) - keep attempts
        ESP_LOGD(TAG, "Reconnected after roam scan (attempt %u/%u)", this->roaming_attempts_, ROAMING_MAX_ATTEMPTS);
      }
    } else {
      // Normal connection (boot, credentials changed, etc.)
      this->roaming_attempts_ = 0;
    }
    this->roaming_state_ = RoamingState::IDLE;
    this->roaming_target_bssid_ = {};
    this->roaming_scan_end_ = 0;

    // Clear all priority penalties - the next reconnect will happen when an AP disconnects,
    // which means the landscape has likely changed and previous tracked failures are stale
    this->clear_all_bssid_priorities_();

#ifdef USE_WIFI_FAST_CONNECT
    this->save_fast_connect_settings_(this->wifi_bssid(), get_wifi_channel());
#endif

    this->release_scan_results_();

#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
    // Notify listeners now that state machine has reached STA_CONNECTED
    // This ensures wifi.connected condition returns true in listener automations
    this->notify_connect_state_listeners_();
#endif

#if defined(USE_ESP8266) && defined(USE_WIFI_IP_STATE_LISTENERS) && defined(USE_WIFI_MANUAL_IP)
    // On ESP8266, GOT_IP event may not fire for static IP configurations,
    // so notify IP state listeners here as a fallback.
    if (const WiFiAP *config = this->get_selected_sta_(); config && config->has_manual_ip()) {
      this->notify_ip_state_listeners_();
    }
#endif

    return;
  }

  if (now - this->action_started_ > WIFI_CONNECT_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Connection timeout, aborting connection attempt");
    this->wifi_disconnect_();
    this->retry_connect();
    return;
  }

  if (this->error_from_callback_) {
    // ESP8266: logging done in callback, listeners deferred via pending_.disconnect
    // Other platforms: just log generic failure message
#ifndef USE_ESP8266
    ESP_LOGW(TAG, "Connecting to network failed (callback)");
#endif
    this->retry_connect();
    return;
  }

  if (status == WiFiSTAConnectStatus::CONNECTING) {
    return;
  }

  if (status == WiFiSTAConnectStatus::ERROR_NETWORK_NOT_FOUND) {
    ESP_LOGW(TAG, "Network no longer found");
    this->retry_connect();
    return;
  }

  if (status == WiFiSTAConnectStatus::ERROR_CONNECT_FAILED) {
    ESP_LOGW(TAG, "Connecting to network failed");
    this->retry_connect();
    return;
  }

  ESP_LOGW(TAG, "Unknown connection status %d", (int) status);
  this->retry_connect();
}

/// Determine the next retry phase based on current state and failure conditions
/// This function examines the current retry phase, number of retries, and failure reasons
/// to decide what phase to move to next. It does not modify any state - it only returns
/// the recommended next phase.
///
/// @return The next WiFiRetryPhase to transition to (may be same as current phase if should retry)
WiFiRetryPhase WiFiComponent::determine_next_phase_() {
  switch (this->retry_phase_) {
    case WiFiRetryPhase::INITIAL_CONNECT:
#ifdef USE_WIFI_FAST_CONNECT
    case WiFiRetryPhase::FAST_CONNECT_CYCLING_APS:
      // INITIAL_CONNECT and FAST_CONNECT_CYCLING_APS: no retries, try next AP or fall back to scan
      if (this->selected_sta_index_ < static_cast<int8_t>(this->sta_.size()) - 1) {
        return WiFiRetryPhase::FAST_CONNECT_CYCLING_APS;  // Move to next AP
      }
#endif
      // Check if we should try explicit hidden networks before scanning
      // This handles reconnection after connection loss where first network is hidden
      if (!this->sta_.empty() && this->sta_[0].get_hidden()) {
        return WiFiRetryPhase::EXPLICIT_HIDDEN;
      }
      // No more APs to try, fall back to scan
      return WiFiRetryPhase::SCAN_CONNECTING;

    case WiFiRetryPhase::EXPLICIT_HIDDEN: {
      // Try all explicitly hidden networks before scanning
      if (this->num_retried_ + 1 < WIFI_RETRY_COUNT_PER_SSID) {
        return WiFiRetryPhase::EXPLICIT_HIDDEN;  // Keep retrying same SSID
      }

      // Exhausted retries on current SSID - check for more explicitly hidden networks
      // Stop when we reach a visible network (proceed to scanning)
      size_t next_index = this->selected_sta_index_ + 1;
      if (next_index < this->sta_.size() && this->sta_[next_index].get_hidden()) {
        // Found another explicitly hidden network
        return WiFiRetryPhase::EXPLICIT_HIDDEN;
      }

      // No more consecutive explicitly hidden networks
      // If ALL networks are hidden, skip scanning and go directly to restart
      if (this->find_first_non_hidden_index_() < 0) {
        return WiFiRetryPhase::RESTARTING_ADAPTER;
      }
      // Otherwise proceed to scanning for non-hidden networks
      return WiFiRetryPhase::SCAN_CONNECTING;
    }

    case WiFiRetryPhase::SCAN_CONNECTING:
      // If scan found no networks or no matching networks, skip to hidden network mode
      if (this->scan_result_.empty() || !this->scan_result_[0].get_matches()) {
        return WiFiRetryPhase::RETRY_HIDDEN;
      }

      if (this->num_retried_ + 1 < WIFI_RETRY_COUNT_PER_BSSID) {
        return WiFiRetryPhase::SCAN_CONNECTING;  // Keep retrying same BSSID
      }

      // Exhausted retries on current BSSID (scan_result_[0])
      // Its priority has been decreased, so on next scan it will be sorted lower
      // and we'll try the next best BSSID.
      // Check if there are any potentially hidden networks to try
      if (this->find_next_hidden_sta_(-1) >= 0) {
        return WiFiRetryPhase::RETRY_HIDDEN;  // Found hidden networks to try
      }
      // No hidden networks - always go through RESTARTING_ADAPTER phase
      // This ensures num_retried_ gets reset and a fresh scan is triggered
      // The actual adapter restart will be skipped if DPP/captive portal/improv is active
      return WiFiRetryPhase::RESTARTING_ADAPTER;

    case WiFiRetryPhase::RETRY_HIDDEN:
      // If no hidden SSIDs to try (selected_sta_index_ == -1), skip directly to rescan
      if (this->selected_sta_index_ >= 0) {
        if (this->num_retried_ + 1 < WIFI_RETRY_COUNT_PER_SSID) {
          return WiFiRetryPhase::RETRY_HIDDEN;  // Keep retrying same SSID
        }

        // Exhausted retries on current SSID - check if there are more potentially hidden SSIDs to try
        if (this->selected_sta_index_ < static_cast<int8_t>(this->sta_.size()) - 1) {
          // Check if find_next_hidden_sta_() would actually find another hidden SSID
          // as it might have been seen in the scan results and we want to skip those
          // otherwise we will get stuck in RETRY_HIDDEN phase
          if (this->find_next_hidden_sta_(this->selected_sta_index_) != -1) {
            // More hidden SSIDs available - stay in RETRY_HIDDEN, advance will happen in retry_connect()
            return WiFiRetryPhase::RETRY_HIDDEN;
          }
        }
      }
      // Exhausted all potentially hidden SSIDs - always go through RESTARTING_ADAPTER
      // This ensures num_retried_ gets reset and a fresh scan is triggered
      // The actual adapter restart will be skipped if DPP/captive portal/improv is active
      return WiFiRetryPhase::RESTARTING_ADAPTER;

    case WiFiRetryPhase::RESTARTING_ADAPTER:
      // After restart, go back to explicit hidden if we went through it initially
      if (this->went_through_explicit_hidden_phase_()) {
        return WiFiRetryPhase::EXPLICIT_HIDDEN;
      }
      // Skip scanning when captive portal/improv is active to avoid disrupting AP,
      // BUT only if we've already completed at least one scan AFTER the portal started.
      // When captive portal first starts, scan results may be filtered/stale, so we need
      // to do one full scan to populate available networks for the captive portal UI.
      //
      // WHY SCANNING DISRUPTS AP MODE:
      // WiFi scanning requires the radio to leave the AP's channel and hop through
      // other channels to listen for beacons. During this time (even for passive scans),
      // the AP cannot service connected clients - they experience disconnections or
      // timeouts. On ESP32, even passive scans cause brief but noticeable disruptions
      // that break captive portal HTTP requests and DNS lookups.
      //
      // BLIND RETRY MODE:
      // When captive portal/improv is active, we use RETRY_HIDDEN as a "try all networks
      // blindly" mode. Since retry_hidden_mode_ is set to BLIND_RETRY (in RESTARTING_ADAPTER
      // transition), find_next_hidden_sta_() will treat ALL configured networks as
      // candidates, cycling through them without requiring scan results.
      //
      // This allows users to configure WiFi via captive portal while the device keeps
      // attempting to connect to all configured networks in sequence.
      // Captive portal and Improv BLE list the networks found, so they get one scan after they start.
      // DPP needs no scan results.
      if (this->is_network_list_provisioning_active_()) {
        if (!this->provisioning_needs_scan_) {
          return WiFiRetryPhase::RETRY_HIDDEN;
        }
        // Need to scan for the network list
      } else if (this->is_dpp_active_()) {
        return WiFiRetryPhase::RETRY_HIDDEN;
      }
      return WiFiRetryPhase::SCAN_CONNECTING;
  }

  // Should never reach here
  return WiFiRetryPhase::SCAN_CONNECTING;
}

/// Transition from current retry phase to a new phase with logging and phase-specific setup
/// This function handles the actual state change, including:
/// - Logging the phase transition
/// - Resetting the retry counter
/// - Performing phase-specific initialization (e.g., advancing AP index, starting scans)
///
/// @param new_phase The phase we're transitioning TO
/// @return true if connection attempt should be skipped (scan started or no networks to try)
///         false if caller can proceed with connection attempt
bool WiFiComponent::transition_to_phase_(WiFiRetryPhase new_phase) {
  WiFiRetryPhase old_phase = this->retry_phase_;

  // No-op if staying in same phase
  if (old_phase == new_phase) {
    return false;
  }

  ESP_LOGD(TAG, "Retry phase: %s → %s", LOG_STR_ARG(retry_phase_to_log_string(old_phase)),
           LOG_STR_ARG(retry_phase_to_log_string(new_phase)));

  this->retry_phase_ = new_phase;
  this->num_retried_ = 0;  // Reset retry counter on phase change

  // Phase-specific setup
  switch (new_phase) {
#ifdef USE_WIFI_FAST_CONNECT
    case WiFiRetryPhase::FAST_CONNECT_CYCLING_APS: {
      // Move to next configured AP - clear old scan data so new AP is tried with config only
      this->selected_sta_index_++;
      ScanResultsLock lock(this);
      this->scan_result_.clear();
      break;
    }
#endif

    case WiFiRetryPhase::EXPLICIT_HIDDEN:
      // Starting explicit hidden phase - reset to first network
      this->selected_sta_index_ = 0;
      break;

    case WiFiRetryPhase::SCAN_CONNECTING:
      // Transitioning to scan-based connection
#ifdef USE_WIFI_FAST_CONNECT
      if (old_phase == WiFiRetryPhase::FAST_CONNECT_CYCLING_APS) {
        ESP_LOGI(TAG, "Fast connect exhausted, falling back to scan");
      }
#endif
      // Trigger scan if we have no scan result for a configured network OR if transitioning from phases that
      // need fresh scan
      if (this->scan_result_.empty() || !this->scan_result_[0].get_matches() ||
          old_phase == WiFiRetryPhase::EXPLICIT_HIDDEN || old_phase == WiFiRetryPhase::RETRY_HIDDEN ||
          old_phase == WiFiRetryPhase::RESTARTING_ADAPTER) {
        this->selected_sta_index_ = -1;  // Will be set after scan completes
        this->start_scanning();
        return true;  // Started scan, wait for completion
      }
      // Already have scan results - selected_sta_index_ should already be synchronized
      // (set in check_scanning_finished() when scan completed)
      // No need to reset it here
      break;

    case WiFiRetryPhase::RETRY_HIDDEN:
      // Always reset to first candidate when entering this phase.
      // This phase can be entered from:
      // - SCAN_CONNECTING: normal flow, find_next_hidden_sta_() skips networks visible in scan
      // - RESTARTING_ADAPTER: captive portal active, find_next_hidden_sta_() tries ALL networks
      //
      // The retry_hidden_mode_ controls the behavior:
      // - SCAN_BASED: scan_result_ is checked, visible networks are skipped
      // - BLIND_RETRY: scan_result_ is ignored, all networks become candidates
      // We don't clear scan_result_ here - the mode controls whether it's consulted.
      this->selected_sta_index_ = this->find_next_hidden_sta_(-1);

      if (this->selected_sta_index_ == -1) {
        ESP_LOGD(TAG, "All SSIDs visible or already tried, skipping hidden mode");
      }
      break;

    case WiFiRetryPhase::RESTARTING_ADAPTER:
      // Skip actual adapter restart if a portal/improv is active
      // This allows state machine to reset num_retried_ and trigger fresh scan
      // without disrupting the portal/improv connection
      if (!this->is_provisioning_active_()) {
        this->restart_adapter();
      } else {
        // Even when skipping full restart, disconnect to clear driver state
        // Without this, platforms like LibreTiny may think we're still connecting
        this->wifi_disconnect_();
        // And clear the error flag, as restart_adapter() does: COOLDOWN leads to
        // check_connecting_finished() without start_connecting(), so a stale
        // error would fail a connection the driver completes meanwhile.
        this->error_from_callback_ = false;
      }
      // Clear scan flag - we're starting a new retry cycle
      // This is critical for DPP/captive portal/improv flow: when determine_next_phase_()
      // returns RETRY_HIDDEN (because scanning is skipped), find_next_hidden_sta_()
      // will see BLIND_RETRY mode and treat ALL networks as candidates,
      // effectively cycling through all configured networks without scan results.
      this->retry_hidden_mode_ = RetryHiddenMode::BLIND_RETRY;
      // Always enter cooldown after restart (or skip-restart) to allow stabilization
      // Use extended cooldown when AP is active to avoid constant scanning that blocks DNS
      this->start_cooldown_();
      // Return true to indicate we should wait (go to COOLDOWN) instead of immediately connecting
      return true;

    default:
      break;
  }

  return false;  // Did not start scan, can proceed with connection
}

void WiFiComponent::clear_all_bssid_priorities_() {
  if (!this->sta_priorities_.empty()) {
    decltype(this->sta_priorities_)().swap(this->sta_priorities_);
  }
}

/// Log failed connection attempt and decrease BSSID priority to avoid repeated failures
/// This function identifies which BSSID was attempted (from scan results or config),
/// decreases its priority to discourage future attempts, and logs the change. The priority
/// drops by 1. An access point that a scan found and that already failed since the last
/// connection drops below the lowest stored priority instead. A failure at the minimum
/// priority (-128) of an access point a scan picked clears all stored priorities, so the
/// configured ones apply again; outside a scan it stays at the minimum.
///
/// The priority degradation system ensures that failed BSSIDs are automatically sorted
/// lower in subsequent scans, naturally cycling through different APs without explicit
/// BSSID tracking within a scan cycle.
///
/// Priority sources:
/// - SCAN_CONNECTING phase: Uses BSSID from scan_result_[0] (best match after sorting)
/// - Other phases: Uses BSSID from config if explicitly specified by user or fast_connect
///
/// If no BSSID is available (SSID-only connection), priority adjustment is skipped.
///
/// IMPORTANT: Priority is only decreased on the LAST attempt for a BSSID in SCAN_CONNECTING phase.
/// This prevents false positives from transient WiFi stack state issues after scanning.
/// Single failures don't necessarily mean the AP is bad - two genuine failures provide
/// higher confidence before degrading priority and skipping the BSSID in future scans.
void WiFiComponent::log_and_adjust_priority_for_failed_connect_() {
  // Determine which BSSID we tried to connect to:
  // the best scan result (index 0) while scanning, otherwise the config's BSSID (fast_connect or user-specified)
  const WiFiAP *config = this->get_selected_sta_();
  const bool scanning = this->retry_phase_ == WiFiRetryPhase::SCAN_CONNECTING;
  const bssid_t *failed_bssid = nullptr;
  const char *ssid = "";
  if (scanning && !this->scan_result_.empty()) {
    failed_bssid = &this->scan_result_[0].get_bssid();
    ssid = this->scan_result_[0].ssid_.c_str();
  } else if (config != nullptr) {
    if (config->has_bssid())
      failed_bssid = &config->get_bssid();
    ssid = config->ssid_.c_str();
  }

  if (failed_bssid == nullptr) {
    return;  // No BSSID to penalize
  }

  // Decrease priority only on the last attempt for this phase, to avoid false positives from transient
  // WiFi stack issues
  const bool is_last_attempt = this->num_retried_ + 1 >= get_max_retries_for_phase(this->retry_phase_);

  const int8_t configured_priority = config ? config->get_priority() : 0;
  // A successful connection clears the list, so start from the configured priority again
  int8_t old_priority = configured_priority;
  int8_t floor = std::numeric_limits<int8_t>::max();
  for (const auto &pri : this->sta_priorities_) {
    if (pri.bssid == *failed_bssid)
      old_priority = pri.priority;
    floor = std::min(floor, pri.priority);
  }
  int8_t new_priority = old_priority;

  if (is_last_attempt) {
    if (old_priority == std::numeric_limits<int8_t>::min() && scanning) {
      // The scan picked it, so every access point it found is at the minimum too and this one would win every tie on
      // signal strength: start again from the configured priorities. Outside a scan it stays at the minimum, since
      // a network that is out of range says nothing about the others.
      ESP_LOGD(TAG, "Clearing BSSID priorities (at minimum)");
      this->clear_all_bssid_priorities_();
      new_priority = configured_priority;
    } else {
      // Seen in the scan and already failed since the last connection: drop below every other access point, so one
      // that keeps refusing does not hold off the others for one round per point of its priority
      if (!scanning || old_priority >= configured_priority)
        floor = old_priority;
      new_priority = std::max<int>(floor - 1, std::numeric_limits<int8_t>::min());
      this->set_sta_priority(*failed_bssid, new_priority);
    }
  }
  char bssid_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  format_mac_addr_upper(failed_bssid->data(), bssid_s);
  ESP_LOGD(TAG, "Failed " LOG_SECRET("'%s'") " " LOG_SECRET("(%s)") ", priority %d → %d", ssid, bssid_s, old_priority,
           new_priority);
}

/// Handle target advancement or retry counter increment when staying in the same phase
/// This function is called when a connection attempt fails and determine_next_phase_() indicates
/// we should stay in the current phase. It decides whether to:
/// - Advance to the next target (AP in fast_connect, SSID in hidden mode)
/// - Or increment the retry counter to try the same target again
///
/// Phase-specific behavior:
/// - FAST_CONNECT_CYCLING_APS: Always advance to next AP (no retries per AP)
/// - RETRY_HIDDEN: Advance to next SSID after exhausting retries on current SSID
/// - Other phases: Increment retry counter (will retry same target)
void WiFiComponent::advance_to_next_target_or_increment_retry_() {
  WiFiRetryPhase current_phase = this->retry_phase_;

  // Check if we need to advance to next AP/SSID within the same phase
#ifdef USE_WIFI_FAST_CONNECT
  if (current_phase == WiFiRetryPhase::FAST_CONNECT_CYCLING_APS) {
    // Fast connect: always advance to next AP (no retries per AP)
    this->selected_sta_index_++;
    this->num_retried_ = 0;
    ESP_LOGD(TAG, "Next AP in %s", LOG_STR_ARG(retry_phase_to_log_string(this->retry_phase_)));
    return;
  }
#endif

  if (current_phase == WiFiRetryPhase::EXPLICIT_HIDDEN && this->num_retried_ + 1 >= WIFI_RETRY_COUNT_PER_SSID) {
    // Explicit hidden: exhausted retries on current SSID, find next explicitly hidden network
    // Stop when we reach a visible network (proceed to scanning)
    size_t next_index = this->selected_sta_index_ + 1;
    if (next_index < this->sta_.size() && this->sta_[next_index].get_hidden()) {
      this->selected_sta_index_ = static_cast<int8_t>(next_index);
      this->num_retried_ = 0;
      ESP_LOGD(TAG, "Next explicit hidden network at index %d", static_cast<int>(next_index));
      return;
    }
    // No more consecutive explicit hidden networks found - fall through to trigger phase change
  }

  if (current_phase == WiFiRetryPhase::RETRY_HIDDEN && this->num_retried_ + 1 >= WIFI_RETRY_COUNT_PER_SSID) {
    // Hidden mode: exhausted retries on current SSID, find next potentially hidden SSID
    // If first network is marked hidden, we went through EXPLICIT_HIDDEN phase
    // In that case, skip networks marked hidden:true (already tried)
    // Otherwise, include them (they haven't been tried yet)
    int8_t next_index = this->find_next_hidden_sta_(this->selected_sta_index_);
    if (next_index != -1) {
      // Found another potentially hidden SSID
      this->selected_sta_index_ = next_index;
      this->num_retried_ = 0;
      return;
    }
    // No more potentially hidden SSIDs - set selected_sta_index_ to -1 to trigger phase change
    // This ensures determine_next_phase_() will skip the RETRY_HIDDEN logic and transition out
    this->selected_sta_index_ = -1;
    // Return early - phase change will happen on next wifi_loop() iteration
    return;
  }

  // Don't increment retry counter if we're in a scan phase with no valid targets
  if (this->needs_scan_results_()) {
    return;
  }

  // Increment retry counter to try the same target again
  this->num_retried_++;
  ESP_LOGD(TAG, "Retry attempt %u/%u in phase %s", this->num_retried_ + 1,
           get_max_retries_for_phase(this->retry_phase_), LOG_STR_ARG(retry_phase_to_log_string(this->retry_phase_)));
}

void WiFiComponent::retry_connect() {
  // Retrying moves the channel and drops an OTA client on the AP. Not start_cooldown_(): DPP hops too
  if (this->ota_hold_()) {
    this->state_ = WIFI_COMPONENT_STATE_COOLDOWN;
    this->action_started_ = millis();
    return;
  }
  // Handle roaming state transitions - preserve attempts counter to prevent ping-pong
  // to unreachable APs after ROAMING_MAX_ATTEMPTS failures
  if (this->roaming_state_ == RoamingState::CONNECTING) {
    // Roam connection failed - transition to reconnecting
    ESP_LOGD(TAG, "Roam failed, reconnecting (attempt %u/%u)", this->roaming_attempts_, ROAMING_MAX_ATTEMPTS);
    this->roaming_state_ = RoamingState::RECONNECTING;
  } else if (this->is_roaming_scan_active()) {
    // Disconnected during roam scan - transition to RECONNECTING so the attempts
    // counter is preserved when reconnection succeeds (IDLE would reset it)
    ESP_LOGD(TAG, "Disconnected during roam scan (attempt %u/%u)", this->roaming_attempts_, ROAMING_MAX_ATTEMPTS);
    this->roaming_state_ = RoamingState::RECONNECTING;
  } else if (this->roaming_state_ == RoamingState::IDLE) {
    // Check if a roaming scan recently completed - on ESP8266, going off-channel
    // during scan can cause a delayed Beacon Timeout 8-20 seconds after scan finishes.
    // Transition to RECONNECTING so the attempts counter is preserved on reconnect.
    if (this->roaming_scan_end_ != 0 && millis() - this->roaming_scan_end_ < ROAMING_SCAN_GRACE_PERIOD) {
      ESP_LOGD(TAG, "Disconnect after roam scan (attempt %u/%u)", this->roaming_attempts_, ROAMING_MAX_ATTEMPTS);
      this->roaming_state_ = RoamingState::RECONNECTING;
    } else {
      // Not a roaming-triggered reconnect, reset state
      this->clear_roaming_state_();
    }
  }
  // RECONNECTING: keep state and counter, still trying to reconnect

  this->log_and_adjust_priority_for_failed_connect_();

  // Determine next retry phase based on current state
  WiFiRetryPhase current_phase = this->retry_phase_;
  WiFiRetryPhase next_phase = this->determine_next_phase_();

  // Handle phase transitions (transition_to_phase_ handles same-phase no-op internally)
  if (this->transition_to_phase_(next_phase)) {
    return;  // Scan started or adapter restarted (which sets its own state)
  }

  if (next_phase == current_phase) {
    this->advance_to_next_target_or_increment_retry_();
  }

  yield();
  // Check if we have a valid target before building params
  // After exhausting all networks in a phase, selected_sta_index_ may be -1
  // In that case, skip connection and let next wifi_loop() handle phase transition
  if (this->selected_sta_index_ >= 0) {
    WiFiAP params = this->build_params_for_current_phase_();
    this->start_connecting(params);
  }
}

void WiFiComponent::set_power_save_mode(WiFiPowerSaveMode power_save) {
  this->power_save_ = power_save;
#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
  this->configured_power_save_ = power_save;
#endif
}

#ifdef USE_WIFI_DPP
void WiFiComponent::start_dpp_listen_(uint32_t now) {
  this->dpp_listen_started_ = now;
  this->dpp_listening_ = this->wifi_dpp_start_listen_();
}

void WiFiComponent::stop_dpp_listen_() {
  if (!this->dpp_listening_)
    return;
  this->wifi_dpp_stop_listen_();
  this->dpp_listening_ = false;
}
#endif

bool WiFiComponent::is_dpp_active_() {
#ifdef USE_WIFI_DPP
  // A configurator is waited for once the networks have had their timeout, or from boot without any; the retry
  // machine then treats DPP like a portal (blind retries, a long cooldown) whether the supplicant is listening at
  // this moment or not
  return !this->is_provisioning_closed_() &&
         (!this->has_sta() || App.get_loop_component_start_time() - this->last_connected_ > this->dpp_timeout_);
#else
  return false;
#endif
}

bool WiFiComponent::is_captive_portal_active_() {
#ifdef USE_CAPTIVE_PORTAL
  return captive_portal::global_captive_portal != nullptr && captive_portal::global_captive_portal->is_active();
#else
  return false;
#endif
}

bool WiFiComponent::is_ap_portal_active_() {
#ifdef USE_WEBSERVER_CAPTIVE
  if (web_server::global_web_server != nullptr && web_server::global_web_server->is_captive())
    return true;
#endif
  return this->is_captive_portal_active_();
}

// global_web_server is null in safe mode: setup() returns before WebServer is created.
void WiFiComponent::start_ap_portal_() {
  // Only behind an AP that came up; a fallback AP (networks and an ap_timeout) is retried by loop()
  if (!this->ap_setup_)
    return;
  // A scan that already runs can be filtered, or cut off by the start of the AP
  this->provisioning_needs_scan_ = true;
#ifdef USE_CAPTIVE_PORTAL
  if (captive_portal::global_captive_portal != nullptr)
    captive_portal::global_captive_portal->start();
#endif
#ifdef USE_WEBSERVER_CAPTIVE
  if (web_server::global_web_server != nullptr)
    web_server::global_web_server->start_captive();
#endif
#ifdef USE_WIFI_AP_WISP_PORTAL
  this->apply_ap_dns_();  // point the clients at the portal; a failed refresh takes the AP down for loop() to retry
#endif
}

#ifdef USE_WIFI_AP
void WiFiComponent::start_portal_scan_() {
#ifdef USE_CAPTIVE_PORTAL
  // Where the radio scans alongside the AP, the portal can list networks.
  if (captive_portal::global_captive_portal != nullptr && !WIFI_AP_EXCLUSIVE) {
    this->wifi_sta_pre_setup_();
    this->start_scanning();
  }
#endif
}
#endif

void WiFiComponent::end_ap_portal_() {
#ifdef USE_CAPTIVE_PORTAL
  if (this->is_captive_portal_active_())
    captive_portal::global_captive_portal->end();
#endif
#ifdef USE_WEBSERVER_CAPTIVE
  if (web_server::global_web_server != nullptr)
    web_server::global_web_server->end_captive();
#endif
#ifdef USE_WIFI_AP_WISP_PORTAL
  if (this->ap_setup_ && this->ap_offers_own_dns_)
    this->apply_ap_dns_();  // hand the clients the upstream's resolver again
#endif
}
bool WiFiComponent::is_improv_ble_active_() {
#ifdef USE_IMPROV_BLE
  return improv_ble::global_improv_component != nullptr && improv_ble::global_improv_component->is_active();
#else
  return false;
#endif
}

bool WiFiComponent::is_provisioning_active_() {
  return this->is_ap_portal_active_() || this->is_improv_ble_active_() || this->is_dpp_active_();
}

bool WiFiComponent::is_provisioning_closed_() {
#ifdef USE_PROVISIONING
  // The device stays unprovisionable until it is power-cycled
  return provisioning::global_provisioning_manager != nullptr && provisioning::global_provisioning_manager->closed();
#else
  return false;
#endif
}

#if defined(USE_ESP32) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
bool WiFiComponent::request_high_performance() {
  // Already configured for high performance - request satisfied
  if (this->configured_power_save_ == WIFI_POWER_SAVE_NONE) {
    return true;
  }

  // Semaphore initialization failed
  if (this->high_performance_semaphore_ == nullptr) {
    return false;
  }

  // Give the semaphore (non-blocking). This increments the count.
  bool success = xSemaphoreGive(this->high_performance_semaphore_) == pdTRUE;

  // Wake the main loop so the switch to high-performance mode is applied on the
  // next tick instead of waiting up to loop_interval.
  if (success) {
    App.wake_loop_threadsafe();
  }

  return success;
}

bool WiFiComponent::release_high_performance() {
  // Already configured for high performance - nothing to release
  if (this->configured_power_save_ == WIFI_POWER_SAVE_NONE) {
    return true;
  }

  // Semaphore initialization failed
  if (this->high_performance_semaphore_ == nullptr) {
    return false;
  }

  // Take the semaphore (non-blocking). This decrements the count.
  return xSemaphoreTake(this->high_performance_semaphore_, 0) == pdTRUE;
}
#endif  // USE_ESP32 && USE_WIFI_RUNTIME_POWER_SAVE

#ifdef USE_WIFI_FAST_CONNECT
bool WiFiComponent::load_fast_connect_settings_(WiFiAP &params) {
  SavedWifiFastConnectSettings fast_connect_save{};

  if (this->fast_connect_pref_.load(&fast_connect_save)) {
    // Validate saved AP index
    if (fast_connect_save.ap_index < 0 || static_cast<size_t>(fast_connect_save.ap_index) >= this->sta_.size()) {
      ESP_LOGW(TAG, "AP index out of bounds");
      return false;
    }

    // Set selected index for future operations (save, retry, etc)
    this->selected_sta_index_ = fast_connect_save.ap_index;

    // Copy entire config, then override with fast connect data
    params = this->sta_[fast_connect_save.ap_index];

    // Override with saved BSSID/channel from fast connect (SSID/password/etc already copied from config)
    bssid_t bssid{};
    std::copy(fast_connect_save.bssid, fast_connect_save.bssid + 6, bssid.begin());
    params.set_bssid(bssid);
    params.set_channel(fast_connect_save.channel);
    // Fast connect uses specific BSSID+channel, not hidden network probe (even if config has hidden: true)
    params.set_hidden(false);

    ESP_LOGD(TAG, "Loaded fast_connect settings");
#if defined(USE_ESP32) && defined(SOC_WIFI_SUPPORT_5G)
    if ((this->band_mode_ == WIFI_BAND_MODE_5G_ONLY && fast_connect_save.channel < FIRST_5GHZ_CHANNEL) ||
        (this->band_mode_ == WIFI_BAND_MODE_2G_ONLY && fast_connect_save.channel >= FIRST_5GHZ_CHANNEL)) {
      ESP_LOGW(TAG, "Saved channel %u not allowed by band mode, ignoring fast_connect", fast_connect_save.channel);
      this->selected_sta_index_ = -1;
      return false;
    }
#endif
    return true;
  }

  return false;
}

void WiFiComponent::save_fast_connect_settings_(const bssid_t &bssid, uint8_t channel) {
  // selected_sta_index_ is always valid here (called only after successful connection)
  // Fallback to 0 is defensive programming for robustness
  int8_t ap_index = this->selected_sta_index_ >= 0 ? this->selected_sta_index_ : 0;

  // Skip save if settings haven't changed (compare with previously saved settings to reduce flash wear)
  SavedWifiFastConnectSettings previous_save{};
  if (this->fast_connect_pref_.load(&previous_save) && memcmp(previous_save.bssid, bssid.data(), 6) == 0 &&
      previous_save.channel == channel && previous_save.ap_index == ap_index) {
    return;  // No change, nothing to save
  }

  SavedWifiFastConnectSettings fast_connect_save{};
  memcpy(fast_connect_save.bssid, bssid.data(), 6);
  fast_connect_save.channel = channel;
  fast_connect_save.ap_index = ap_index;

  this->fast_connect_pref_.save(&fast_connect_save);

  ESP_LOGD(TAG, "Saved fast_connect settings");
}
#endif

#ifdef USE_WIFI_LEASE_CACHE
void WiFiComponent::load_lease_settings_() {
  if (!this->lease_cache_pref_.load(&this->cached_lease_) || this->cached_lease_.version != SAVED_WIFI_LEASE_VERSION) {
    this->cached_lease_ = {};
    return;
  }
  const uint8_t *ip = reinterpret_cast<const uint8_t *>(&this->cached_lease_.ip);  // network byte order
  ESP_LOGD(TAG, "Loaded cached lease %u.%u.%u.%u (network %d, lease %us)", ip[0], ip[1], ip[2], ip[3],
           this->cached_lease_.ap_index, this->cached_lease_.lease_secs);
}

void WiFiComponent::clear_lease_settings_() {
  if (this->cached_lease_.version == 0)
    return;
  this->cached_lease_ = {};
  this->lease_cache_pref_.save(&this->cached_lease_);
  ESP_LOGD(TAG, "Lease cache: cleared");
}
#endif

WiFiScanResult::WiFiScanResult(const bssid_t &bssid, const char *ssid, size_t ssid_len, uint8_t channel, int8_t rssi,
                               bool with_auth, bool is_hidden)
    : bssid_(bssid),
      channel_(channel),
      rssi_(rssi),
      ssid_(ssid, ssid_len),
      with_auth_(with_auth),
      is_hidden_(is_hidden) {}
bool WiFiScanResult::matches(const WiFiAP &config) const {
  if (config.get_hidden()) {
    // User configured a hidden network, only match actually hidden networks
    // don't match SSID
    if (!this->is_hidden_)
      return false;
  } else if (!config.ssid_.empty()) {
    // check if SSID matches
    if (this->ssid_ != config.ssid_)
      return false;
  } else {
    // network is configured without SSID - match other settings
  }
  // If BSSID configured, only match for correct BSSIDs
  if (config.has_bssid() && config.get_bssid() != this->bssid_)
    return false;

#ifdef USE_WIFI_WPA2_EAP
  // BSSID requires auth but no PSK or EAP credentials given
  if (this->with_auth_ && (config.password_.empty() && !config.get_eap().has_value()))
    return false;

  // BSSID does not require auth, but PSK or EAP credentials given
  if (!this->with_auth_ && (!config.password_.empty() || config.get_eap().has_value()))
    return false;
#else
  // If PSK given, only match for networks with auth (and vice versa)
  if (config.password_.empty() == this->with_auth_)
    return false;
#endif

  // If channel configured, only match networks on that channel.
  if (config.has_channel() && config.get_channel() != this->channel_) {
    return false;
  }
  return true;
}
bool WiFiScanResult::operator==(const WiFiScanResult &rhs) const { return this->bssid_ == rhs.bssid_; }

void WiFiComponent::clear_roaming_state_() {
  this->roaming_attempts_ = 0;
  this->roaming_last_check_ = 0;
  this->roaming_scan_end_ = 0;
  this->roaming_target_bssid_ = {};
  this->roaming_state_ = RoamingState::IDLE;
}

#ifdef USE_ESP32
void WiFiComponent::handle_driver_roam_(const bssid_t &bssid, uint8_t channel) {
  // A driver-initiated roam (e.g. 802.11v BTM) re-associates without the state
  // machine ever leaving STA_CONNECTED, so check_connecting_finished() never runs.
  // Redo its post-connect bookkeeping here. roaming_state_ is deliberately left
  // untouched so an in-flight roaming scan is not orphaned. The BSSID and
  // channel both come from the connected event so the saved pair is consistent:
  // the radio may be off-channel during a roaming scan, and a later queued
  // event may have moved the driver on again by the time this one is processed.
  this->roaming_last_check_ = App.get_loop_component_start_time();
  this->roaming_attempts_ = 0;
  this->roaming_scan_end_ = 0;
  this->clear_all_bssid_priorities_();
#ifdef USE_WIFI_FAST_CONNECT
  this->save_fast_connect_settings_(bssid, channel);
#endif
}
#endif

void WiFiComponent::release_scan_results_() {
  if (!this->keep_scan_results_) {
    ScanResultsLock lock(this);
#if defined(USE_RP2)
    // std::vector - use swap trick since shrink_to_fit is non-binding
    decltype(this->scan_result_)().swap(this->scan_result_);
#else
    // FixedVector::release() frees all memory
    this->scan_result_.release();
#endif
  }
}

#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
void WiFiComponent::notify_connect_state_listeners_() {
  if (!this->pending_.connect_state)
    return;
  this->pending_.connect_state = false;
  // Get current SSID and BSSID from the WiFi driver
  char ssid_buf[SSID_BUFFER_SIZE];
  const char *ssid = this->wifi_ssid_to(ssid_buf);
  bssid_t bssid = this->wifi_bssid();
  this->connect_state_callbacks_.call(StringRef(ssid, strlen(ssid)), bssid);
}

void WiFiComponent::notify_disconnect_state_listeners_() {
  constexpr uint8_t empty_bssid[6] = {};
  this->connect_state_callbacks_.call(StringRef(), empty_bssid);
}
#endif  // USE_WIFI_CONNECT_STATE_LISTENERS

#ifdef USE_WIFI_IP_STATE_LISTENERS
void WiFiComponent::notify_ip_state_listeners_() {
  this->ip_state_callbacks_.call(this->wifi_sta_ip_addresses(), this->get_dns_address(0), this->get_dns_address(1));
}
#endif  // USE_WIFI_IP_STATE_LISTENERS

#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
void WiFiComponent::notify_scan_results_listeners_() { this->scan_results_callbacks_.call(this->scan_result_); }
#endif  // USE_WIFI_SCAN_RESULTS_LISTENERS

void WiFiComponent::force_roam_check() {
  if (!this->is_connected() || this->roaming_state_ != RoamingState::IDLE || this->roaming_suppressed_()) {
    ESP_LOGD(TAG, "Roam check requested, but not able to check now");
    return;
  }
  // Reset the attempt counter so a prior run of failed roams doesn't block this explicit request
  // Note that this re-arms automatic roaming if enabled.
  this->roaming_attempts_ = 0;
  this->check_roaming_(millis());
}

#ifdef USE_WIFI_NETWORK_LIST_SCAN
bool WiFiComponent::start_network_list_scan() {
  if (this->network_list_scan_)
    return true;
  if (this->state_ != WIFI_COMPONENT_STATE_STA_CONNECTED || this->roaming_state_ != RoamingState::IDLE ||
      this->ota_hold_())
    return false;
  this->network_list_scan_ = true;  // read when the driver starts the scan
  this->network_list_scan_ = this->start_connected_scan_();
  return this->network_list_scan_;
}

void WiFiComponent::end_network_list_scan() {
  this->network_list_scan_ = false;
  // After a lost connection the results belong to the reconnect
  if (this->is_connected())
    this->release_scan_results_();
}
#endif

void WiFiComponent::check_roaming_(uint32_t now) {
  // Guard: not for hidden networks (may not appear in scan) or a network pinned to one BSSID
  const WiFiAP *selected = this->get_selected_sta_();
  if (selected == nullptr || selected->get_hidden() || selected->has_bssid()) {
    this->roaming_attempts_ = ROAMING_MAX_ATTEMPTS;  // Stop checking forever
    return;
  }

  this->roaming_last_check_ = now;
  this->roaming_attempts_++;

  // Guard: skip scan if signal is already good (no meaningful improvement possible)
  int8_t rssi = this->wifi_rssi();
  if (rssi > ROAMING_GOOD_RSSI) {
    ESP_LOGD(TAG, "Roam check skipped, signal good (%d dBm, attempt %u/%u)", rssi, this->roaming_attempts_,
             ROAMING_MAX_ATTEMPTS);
    return;
  }

  ESP_LOGD(TAG, "Roam scan (%d dBm, attempt %u/%u)", rssi, this->roaming_attempts_, ROAMING_MAX_ATTEMPTS);
  this->start_connected_scan_();
}

bool WiFiComponent::start_connected_scan_() {
  this->roaming_state_ = RoamingState::SCANNING;
  if (this->wifi_scan_start_(this->passive_scan_))
    return true;
  // Scan failed to start (e.g. busy) - don't get stuck in SCANNING forever
  ESP_LOGD(TAG, "Scan while connected failed to start");
  this->roaming_state_ = RoamingState::IDLE;
  return false;
}

void WiFiComponent::process_roaming_scan_() {
  this->scan_done_ = false;
  // Default to IDLE - will be set to CONNECTING if we find a better AP
  this->roaming_state_ = RoamingState::IDLE;
  // Record when scan completed so delayed disconnects (e.g., ESP8266 Beacon Timeout)
  // can be attributed to the scan and avoid resetting the attempts counter
  this->roaming_scan_end_ = millis();

#ifdef USE_WIFI_NETWORK_LIST_SCAN
  // The requester reads the results and frees them
  if (this->network_list_scan_)
    return;
#endif

  // Get current connection info
  int8_t current_rssi = this->wifi_rssi();
  // Guard: must still be connected (RSSI may have become invalid during scan), and a scan that ends during an
  // upload over the AP must not move the channel
  if (current_rssi == WIFI_RSSI_DISCONNECTED || this->ota_hold_()) {
    this->release_scan_results_();
    return;
  }

  char ssid_buf[SSID_BUFFER_SIZE];
  StringRef current_ssid(this->wifi_ssid_to(ssid_buf));
  bssid_t current_bssid = this->wifi_bssid();

  // Find best candidate: same SSID, different BSSID
  const WiFiScanResult *best = nullptr;
  char bssid_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];

  for (const auto &result : this->scan_result_) {
    if (result.ssid_ != current_ssid)
      continue;
    // Either reading of the connected AP can be far too low around a scan on ESP8266; use the stronger one
    if (result.get_bssid() == current_bssid) {
      current_rssi = std::max(current_rssi, result.get_rssi());
      continue;
    }

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    format_mac_addr_upper(result.get_bssid().data(), bssid_buf);
    ESP_LOGV(TAG, "Roam candidate %s %d dBm", bssid_buf, result.get_rssi());
#endif

    // Track the best candidate
    if (best == nullptr || result.get_rssi() > best->get_rssi()) {
      best = &result;
    }
  }

  // Check if best candidate meets minimum improvement threshold
  const WiFiAP *selected = this->get_selected_sta_();
  int8_t improvement = (best == nullptr) ? 0 : best->get_rssi() - current_rssi;
  if (selected == nullptr || improvement < ROAMING_MIN_IMPROVEMENT) {
    ESP_LOGV(TAG, "Roam best %+d dB (need +%d), attempt %u/%u", improvement, ROAMING_MIN_IMPROVEMENT,
             this->roaming_attempts_, ROAMING_MAX_ATTEMPTS);
    this->release_scan_results_();
    return;
  }

  format_mac_addr_upper(best->get_bssid().data(), bssid_buf);
  ESP_LOGI(TAG, "Roaming to %s (%+d dB)", bssid_buf, improvement);

  WiFiAP roam_params = *selected;
  apply_scan_result_to_params(roam_params, *best);

  // Mark as roaming attempt - affects retry behavior if connection fails
  this->roaming_state_ = RoamingState::CONNECTING;
  this->roaming_target_bssid_ = best->get_bssid();  // Must read before releasing scan results

  this->release_scan_results_();

  // Connect directly - wifi_sta_connect_ handles disconnect internally
  this->start_connecting(roam_params);
}

#ifdef USE_WIFI_MANUAL_IP
optional<ManualIP> WiFiAP::get_manual_ip() const {
  if (!this->has_manual_ip())
    return {};
  uint8_t b[MANUAL_IP_ENTRY_SIZE];
  progmem_memcpy(b, MANUAL_IP_TABLE + this->manual_ip_index_ * MANUAL_IP_ENTRY_SIZE, sizeof(b));
  auto ip = [&b](size_t i) { return network::IPAddress(b[i], b[i + 1], b[i + 2], b[i + 3]); };
  return ManualIP{ip(0), ip(4), ip(8), ip(12), ip(16)};
}
#endif

WiFiComponent *global_wifi_component;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::wifi
#endif
