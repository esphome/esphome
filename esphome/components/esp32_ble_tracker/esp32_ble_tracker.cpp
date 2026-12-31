#ifdef USE_ESP32

#include "esp32_ble_tracker.h"
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#ifndef CONFIG_BT_CONTROLLER_DISABLED
#include <esp_bt.h>
#endif
#include <esp_bt_defs.h>
#include <esp_bt_main.h>
#include <esp_gap_ble_api.h>
#include <freertos/FreeRTOS.h>
#include <freertos/FreeRTOSConfig.h>
#include <freertos/task.h>
#include <cinttypes>

#ifdef USE_OTA
#include "esphome/components/ota/ota_backend.h"
#endif

#ifdef USE_ESP32_BLE_SOFTWARE_COEXISTENCE
#include <private/esp_coexist_internal.h>
#endif

#if (defined(USE_WIFI_AP) && defined(USE_ESP32_BLE_TRACKER_SHORT_SCAN_WINDOW)) || \
    defined(USE_ESP32_BLE_TRACKER_SCAN_PAUSE)
#include "esphome/components/wifi/wifi_component.h"
#endif

// bt_trace.h
#undef TAG

namespace esphome::esp32_ble_tracker {

ESPHOME_LOG_TAG(TAG, "esp32_ble_tracker");

// Indexed by ScannerState; STOPPED prints UNKNOWN
PROGMEM_STRING_TABLE(ScannerStateStrings, "IDLE", "STARTING", "RUNNING", "FAILED", "STOPPING", "UNKNOWN");

ESP32BLETracker *global_esp32_ble_tracker = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

float ESP32BLETracker::get_setup_priority() const { return setup_priority::AFTER_BLUETOOTH; }

void ESP32BLETracker::setup() {
  if (this->parent_->is_failed()) {
    this->mark_failed();
    ESP_LOGE(TAG, "BLE Tracker was marked failed by ESP32BLE");
    return;
  }

  global_esp32_ble_tracker = this;

#ifdef USE_OTA_STATE_LISTENER
  ota::get_global_ota_callback()->add_global_state_listener(this);
#endif
}

#ifdef USE_OTA_STATE_LISTENER
void ESP32BLETracker::on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *comp) {
  if (state == ota::OTA_STARTED) {
    ESP_LOGD(TAG, "Stopping scan for OTA");
    this->scan_continuous_before_ota_ = this->scan_continuous_;
    this->stop_scan();
#ifdef ESPHOME_ESP32_BLE_TRACKER_CLIENT_COUNT
    for (auto *client : this->clients_) {
      client->disconnect();
    }
#endif
  } else if ((state == ota::OTA_ERROR || state == ota::OTA_ABORT) && this->scan_continuous_before_ota_) {
    this->scan_continuous_before_ota_ = false;
    this->scan_continuous_ = true;
    // loop() restarts the scan once the scanner and clients are idle; wake it,
    // since the OTA's scan stop may have finished passes ago.
    this->state_version_++;
  }
}
#endif

void ESP32BLETracker::loop() {
  if (!this->parent_->is_active()) {
    return;
  }
#if defined(USE_WIFI_AP) && defined(USE_ESP32_BLE_TRACKER_SHORT_SCAN_WINDOW)
  // The AP state is not versioned; fold its changes in so the window restart runs.
  const bool ap_active = wifi::global_wifi_component->is_ap_active();
  if (ap_active != this->ap_active_) {
    this->ap_active_ = ap_active;
    this->state_version_++;
  }
#endif

  if (this->ble_was_disabled_) {
    this->ble_was_disabled_ = false;
    // First start after boot or after the stack came back.
    if (this->scan_continuous_) {
      this->start_scan();
    }
  }

  // Check for scan timeout - moved here from scheduler to avoid false reboots
  // when the loop is blocked. This must run every iteration for safety.
  if (this->scanner_state_ == ScannerState::RUNNING) {
    switch (this->scan_timeout_state_) {
      case ScanTimeoutState::MONITORING: {
        // Robust time comparison that handles rollover correctly
        // This works because unsigned arithmetic wraps around predictably
        if ((App.get_loop_component_start_time() - this->scan_start_time_) > this->scan_timeout_ms_) {
          // esp32_ble handles a bounded number of events per pass, so a queued
          // scan completion can take FULL_QUEUE_DRAIN_PASSES passes to reach us
          ESP_LOGW(TAG, "Scan timeout exceeded");
          this->scan_timeout_state_ = ScanTimeoutState::EXCEEDED_WAIT;
          this->scan_timeout_grace_passes_ = esp32_ble::FULL_QUEUE_DRAIN_PASSES;
        }
        break;
      }
      case ScanTimeoutState::EXCEEDED_WAIT:
        if (--this->scan_timeout_grace_passes_ != 0)
          break;
        // esp32_ble has had enough passes to drain its queue, and scan is still running
        ESP_LOGE(TAG, "Scan never terminated, rebooting");
        App.reboot();
        break;
      case ScanTimeoutState::INACTIVE:
        break;
    }
  }
#ifdef USE_ESP32_BLE_TRACKER_SCAN_PAUSE
  this->loop_scan_pause_();
#endif

  // Fast path: skip expensive client state counting and processing
  // if no state has changed since last loop iteration.
  //
  // How state changes ensure we reach the code below:
  // - handle_scanner_failure_(): scanner_state_ becomes FAILED via set_scanner_state_(), or
  //   scan_set_param_failed_ requires scanner_state_==RUNNING which can only be reached via
  //   set_scanner_state_(RUNNING) in gap_scan_start_complete_() (scan params are set during
  //   STARTING, not RUNNING, so version is always incremented before this condition is true)
  // - start_scan_(): scanner_state_ becomes IDLE via set_scanner_state_() in cleanup_scan_state_()
  // - try_promote_discovered_clients_(): client enters DISCOVERED via set_state(), or
  //   connecting client finishes (state change), or scanner reaches RUNNING/IDLE
  // - short-window restart: scan_params_ is only written in start_scan_()
  //   (which changes scanner state via set_scanner_state_()),
  //   counts.active/disconnecting only change on client state changes, and
  //   ap_active_ changes bump state_version_ at the top of loop()
  // - OTA error/abort restoring scan_continuous_ bumps state_version_
  // - the end of a scan pause bumps state_version_
  //
  // All conditions that affect the logic below are tied to state changes that increment
  // state_version_, so the fast path is safe.
  if (this->state_version_ == this->last_processed_version_) {
    return;
  }
  this->last_processed_version_ = this->state_version_;

  // State changed - do full processing
  ClientStateCounts counts = this->count_client_states_();
  if (counts != this->client_state_counts_) {
    this->client_state_counts_ = counts;
    ESP_LOGD(TAG, "connecting: %d, discovered: %d, disconnecting: %d, active: %d",
             this->client_state_counts_.connecting, this->client_state_counts_.discovered,
             this->client_state_counts_.disconnecting, this->client_state_counts_.active);
  }

  // Scanner failure: reached when set_scanner_state_(FAILED) or scan_set_param_failed_ set
  if (this->scanner_state_ == ScannerState::FAILED ||
      (this->scan_set_param_failed_ && this->scanner_state_ == ScannerState::RUNNING)) {
    this->handle_scanner_failure_();
  }

#ifdef USE_ESP32_BLE_TRACKER_SHORT_SCAN_WINDOW
  // The programmed window no longer matches the connection or AP state
  // (typically the last connection dropped, or the AP started or stopped):
  // restart so the right window applies now instead of at the end of the scan
  // period. Continuous only (a user-started scan would not restart);
  // !disconnecting matches the restart gate below.
  if (this->scanner_state_ == ScannerState::RUNNING && this->scan_continuous_ && !counts.disconnecting &&
      this->scan_params_.scan_window != this->desired_scan_window_(counts.active)) {
    // Same logical scan period continues: no on_scan_end sweeps for this restart.
    this->stop_scan_same_period_();
  }
#endif
  /*

    Avoid starting the scanner if:
    - we are already scanning
    - we are connecting to a device
    - we are disconnecting from a device

    Otherwise the scanner could fail to ever start again
    and our only way to recover is to reboot.

    https://github.com/espressif/esp-idf/issues/6688

  */

  // Start scan: reached when scanner_state_ becomes IDLE (via set_scanner_state_()) and
  // no clients are in the transient CONNECTING / DISCOVERED / DISCONNECTING states
  // (their state changes increment version when they finish). CONNECTED / ESTABLISHED
  // clients do NOT block this branch.
  if (this->scanner_state_ == ScannerState::IDLE && !counts.connecting && !counts.disconnecting && !counts.discovered) {
    if (this->scan_continuous_ && !this->scan_paused_()) {
#ifdef USE_ESP32_BLE_TRACKER_SAME_PERIOD_RESTART
      // A same-period restart whose period ran out reports that end first, as a normal stop does
      if (this->same_period_restart_ && this->period_scanned_ms_ / 1000 >= this->scan_duration_)
        this->end_same_period_restart_();
#endif
      if (this->scan_continuous_)  // on_scan_end can stop it
        this->start_scan_();
    }
  }
  // Promote discovered clients: reached when a client's state becomes DISCOVERED (via set_state()),
  // or when a blocking condition clears (connecting client finishes, scanner reaches RUNNING/IDLE).
  // All these trigger state_version_ increment, so we'll process and check promotion eligibility.
  // We check both RUNNING and IDLE states because:
  // - RUNNING: gap_scan_event_handler initiates stop_scan_() but promotion can happen immediately
  // - IDLE: Scanner has already stopped (naturally or by gap_scan_event_handler)
  if (counts.discovered && !counts.connecting &&
      (this->scanner_state_ == ScannerState::RUNNING || this->scanner_state_ == ScannerState::IDLE)) {
    this->try_promote_discovered_clients_();
  }
}

void ESP32BLETracker::start_scan() {
  // An explicit start begins its own period, also during a pause
  this->end_same_period_restart_();
  this->start_scan_();
}

void ESP32BLETracker::stop_scan() {
  // V to match the start log: the mode-switch and OTA callers narrate their
  // reason at D themselves, and the user-facing stop action is deliberate.
  ESP_LOGV(TAG, "Stopping scan.");
  this->scan_continuous_ = false;
  // A same-period restart is abandoned with continuous scanning.
  this->end_same_period_restart_();
  this->stop_scan_();
}

void ESP32BLETracker::ble_before_disabled_event_handler() {
  // Tell the controller to stop; a scan still starting has nothing to stop yet.
  if (this->scanner_state_ == ScannerState::RUNNING || this->scanner_state_ == ScannerState::FAILED) {
    this->stop_scan_();
  }
#ifdef ESPHOME_ESP32_BLE_TRACKER_CLIENT_COUNT
  for (auto *client : this->clients_) {
    client->ble_before_disabled_event_handler();
  }
#endif
  this->end_same_period_restart_();
  // The stop above never completes (stack torn down, events dropped); settle
  // here so start_scan_() sees IDLE once the stack is back.
  if (this->scanner_state_ != ScannerState::IDLE) {
    this->cleanup_scan_state_(true);
  }
  // A failure latched by the old stack must not be handled against the next.
  this->scan_start_failed_ = ESP_BT_STATUS_SUCCESS;
  this->scan_set_param_failed_ = ESP_BT_STATUS_SUCCESS;
  this->ble_was_disabled_ = true;
}

bool ESP32BLETracker::stop_scan_() {
  if (this->scanner_state_ != ScannerState::RUNNING && this->scanner_state_ != ScannerState::FAILED) {
    // IDLE means there is nothing to stop; STOPPING means a stop is already in
    // flight and will finish on its own. Neither is an error.
    if (this->scanner_state_ != ScannerState::IDLE && this->scanner_state_ != ScannerState::STOPPING) {
      ESP_LOGE(TAG, "Cannot stop scan: %s", LOG_STR_ARG(ScannerStateStrings::get_log_str(this->scanner_state_)));
    }
    return false;
  }
  // A request that could not be queued stops nothing: the scan and its timeout run on. The stop complete event is
  // handled in loop(), so setting STOPPING after the request is still in time.
  esp_err_t err = esp_ble_gap_stop_scanning();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gap_stop_scanning failed: %d", err);
    return false;
  }
  // Reset timeout state machine when stopping scan
  this->scan_timeout_state_ = ScanTimeoutState::INACTIVE;
  this->set_scanner_state_(ScannerState::STOPPING);
  return true;
}

#ifdef USE_ESP32_BLE_TRACKER_SAME_PERIOD_RESTART
void ESP32BLETracker::end_same_period_restart_() {
  // Stopped already (a pause, a window change): the on_scan_end and IDLE report it held back go out now.
  const bool held_back = this->same_period_restart_ && this->scanner_state_ == ScannerState::IDLE;
  this->same_period_restart_ = false;
#ifdef USE_ESP32_BLE_TRACKER_SCAN_PAUSE
  this->paused_ = false;
  this->new_scan_part_ = true;  // a start, a stop or a connect: the next scan gets a full part
#endif
  if (held_back) {
    // As in a normal stop, so a start_scan in on_scan_end waits for IDLE; set directly, nothing is reported
    this->scanner_state_ = ScannerState::STOPPING;
    this->cleanup_scan_state_(true);
  }
}

bool ESP32BLETracker::stop_scan_same_period_() {
  // Set before the stop so its STOPPING report is suppressed too; kept only when the stop was issued.
  this->same_period_restart_ = true;
  const bool issued = this->stop_scan_();
  this->same_period_restart_ = issued;
  if (issued)
    this->period_scanned_ms_ += App.get_loop_component_start_time() - this->scan_start_time_;
  return issued;
}
#endif

#ifdef USE_ESP32_BLE_TRACKER_SCAN_PAUSE
// Spread a time over +-30 % so the scan cannot stay in step with an advertiser's period.
static uint32_t vary_scan_pause_time(uint32_t ms) { return ms - ms * 3 / 10 + random_uint32() % (ms * 6 / 10 + 1); }

// Wi-Fi is congested once this many frames have waited in its driver for CONGESTED_AFTER_MS; the scan then pauses
// after each scan part until CONGESTED_HOLD_MS pass without that.
static constexpr uint32_t CONGESTED_TX_BACKLOG = 12;
static constexpr uint32_t CONGESTED_AFTER_MS = 1000;
static constexpr uint32_t CONGESTED_HOLD_MS = 30000;

void ESP32BLETracker::update_congested_(uint32_t now) {
  // A dropped link sends nothing; the 1 s starts over once it is back
  const bool connected = wifi::global_wifi_component->is_connected();
  if (!connected || wifi::WiFiComponent::get_tx_backlog() < CONGESTED_TX_BACKLOG) {
    this->backlog_high_ = false;
  } else if (!this->backlog_high_) {
    this->backlog_high_ = true;
    this->backlog_high_since_ = now;
  } else if (now - this->backlog_high_since_ >= CONGESTED_AFTER_MS) {
    if (!this->congested_) {
      ESP_LOGV(TAG, "Wi-Fi congested");
    }
    this->congested_ = true;
    this->congested_until_ = now + CONGESTED_HOLD_MS;
  }
  // Cleared once over, so an old time cannot look ahead after the clock wraps
  if (this->congested_ && (!connected || static_cast<int32_t>(now - this->congested_until_) >= 0)) {
    this->congested_ = false;
    ESP_LOGV(TAG, "Wi-Fi congestion over");
  }
}

void ESP32BLETracker::loop_scan_pause_() {
  const uint32_t now = App.get_loop_component_start_time();
  this->update_congested_(now);
  if (!this->paused_ && !this->congested_)
    return;
  // While scanning, the phase end is the earliest time for the next pause.
  if (static_cast<int32_t>(now - this->pause_phase_end_) < 0)
    return;
  if (this->congested_ && this->scanner_state_ == ScannerState::RUNNING && this->scan_continuous_) {
    this->try_pause_scan_(now);
  } else if (this->paused_) {
    this->paused_ = false;
    this->new_scan_part_ = true;
    this->state_version_++;  // loop() restarts the scan
  }
}

void ESP32BLETracker::try_pause_scan_(uint32_t now) {
  const ClientStateCounts counts = this->count_client_states_();
  const bool pause =
      !counts.connecting && !counts.discovered && !counts.disconnecting && this->stop_scan_same_period_();
  if (pause) {
    ESP_LOGV(TAG, "Pausing scan");
  }
  this->paused_ = pause;
  // A skipped pause waits for the end of the next scan part.
  this->pause_phase_end_ = now + vary_scan_pause_time(pause ? ESPHOME_ESP32_BLE_TRACKER_SCAN_PAUSE_PAUSE_MS
                                                            : ESPHOME_ESP32_BLE_TRACKER_SCAN_PAUSE_SCAN_MS);
}
#endif

void ESP32BLETracker::start_scan_() {
  if (!this->parent_->is_active()) {
    ESP_LOGW(TAG, "Cannot start scan while ESP32BLE is disabled.");
    return;
  }
  if (this->scanner_state_ != ScannerState::IDLE) {
    this->log_unexpected_state_("start scan", ScannerState::IDLE);
    return;
  }
  const uint32_t now = App.get_loop_component_start_time();
  uint32_t duration = this->scan_duration_;
#ifdef USE_ESP32_BLE_TRACKER_SAME_PERIOD_RESTART
  const uint32_t scanned_s = this->period_scanned_ms_ / 1000;
  if (this->same_period_restart_ && scanned_s < duration) {
    // Scan only for what is left of the period, so on_scan_end still fires on time.
    duration -= scanned_s;
  } else {
    this->same_period_restart_ = false;  // a new period; reported from STARTING on
    this->period_scanned_ms_ = 0;
  }
#endif
  this->set_scanner_state_(ScannerState::STARTING);
  ESP_LOGV(TAG, "Starting scan, set scanner state to STARTING.");
#ifdef USE_ESP32_BLE_TRACKER_SCAN_PAUSE
  // A start, stop, connect or pause end begins a new scan part; any other restart keeps it, so a scan that ends on
  // its own still pauses on time.
  if (this->new_scan_part_) {
    this->pause_phase_end_ = now + vary_scan_pause_time(ESPHOME_ESP32_BLE_TRACKER_SCAN_PAUSE_SCAN_MS);
  } else if (static_cast<int32_t>(now - this->pause_phase_end_) > 0) {
    this->pause_phase_end_ = now;  // overdue: clamp so the signed compare cannot wrap after 24.8 days
  }
  this->new_scan_part_ = false;
#endif
#ifdef USE_ESP32_BLE_DEVICE
  this->discovered_log_.clear();
#endif
  this->scan_params_.scan_type = this->scan_active_ ? BLE_SCAN_TYPE_ACTIVE : BLE_SCAN_TYPE_PASSIVE;
  this->scan_params_.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
  this->scan_params_.scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
  this->scan_params_.scan_interval = this->scan_interval_;
#ifdef USE_ESP32_BLE_TRACKER_SHORT_SCAN_WINDOW
  // Count fresh: an automation can start a scan before loop() refreshes the counts.
  const uint32_t window = this->desired_scan_window_(this->count_client_states_().active);
  if (window != this->scan_window_) {
    // Leave airtime for the connection or the AP instead of scanning wall to wall.
    ESP_LOGV(TAG, "Connection or AP active, using %" PRIu32 " unit scan window", window);
  }
#else
  const uint32_t window = this->scan_window_;
#endif
  this->scan_params_.scan_window = window;

  // Start timeout monitoring in loop() instead of using scheduler
  // This prevents false reboots when the loop is blocked
  this->scan_start_time_ = now;
  this->scan_timeout_ms_ = this->scan_duration_ * 2000;  // the full duration, also for a short resumed scan
  this->scan_timeout_state_ = ScanTimeoutState::MONITORING;

  esp_err_t err = esp_ble_gap_set_scan_params(&this->scan_params_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gap_set_scan_params failed: %d", err);
  } else {
    err = esp_ble_gap_start_scanning(duration);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_ble_gap_start_scanning failed: %d", err);
    }
  }
#ifdef USE_ESP32_BLE_TRACKER_SAME_PERIOD_RESTART
  if (err != ESP_OK)
    this->same_period_restart_ = false;  // no start complete will come to end the restart
#endif
}

void ESP32BLETracker::register_client(ESPBTClient *client) {
#ifdef ESPHOME_ESP32_BLE_TRACKER_CLIENT_COUNT
  client->app_id = ++this->app_id_;
  // Give client a pointer to our state_version_ so it can notify us of state changes.
  // This enables loop() fast-path optimization - we skip expensive work when no state changed.
  // Safe because ESP32BLETracker (singleton) outlives all registered clients.
  client->set_tracker_state_version(&this->state_version_);
  this->clients_.push_back(client);
  // Registration is add-only, so the flag is a monotonic OR.
  if (client->wants_parsed_advertisements())
    this->parse_advertisements_ = true;
#endif
}

void ESP32BLETracker::register_listener(ble_device_base::ESPBTDeviceListener *listener) {
#ifdef ESPHOME_BLE_DEVICE_BASE_LISTENER_COUNT
  // Neutral BLEHub path (migrated sensors): parsed-advertisement consumers only.
  this->neutral_listeners_.push_back(listener);
  this->parse_advertisements_ = true;
#endif
}

void ESP32BLETracker::register_listener(ESPBTDeviceListener *listener) {
#ifdef ESPHOME_ESP32_BLE_TRACKER_LISTENER_COUNT
  listener->set_parent(this);
  this->listeners_.push_back(listener);
  this->parse_advertisements_ = true;
#endif
}

void ESP32BLETracker::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  // Note: This handler is called from the main loop context, not directly from the BT task.
  // The esp32_ble component queues events via enqueue_ble_event() and processes them in loop().
  switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
      this->gap_scan_set_param_complete_(param->scan_param_cmpl);
      break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
      this->gap_scan_start_complete_(param->scan_start_cmpl);
      break;
    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
      this->gap_scan_stop_complete_(param->scan_stop_cmpl);
      break;
    default:
      break;
  }
    // Forward all events to clients (scan results are handled separately via gap_scan_event_handler)
#ifdef ESPHOME_ESP32_BLE_TRACKER_CLIENT_COUNT
  for (auto *client : this->clients_) {
    client->gap_event_handler(event, param);
  }
#endif
}

void ESP32BLETracker::gap_scan_event_handler(const BLEScanResult &scan_result) {
  // Note: This handler is called from the main loop context via esp32_ble's event queue.
  // We process advertisements immediately instead of buffering them.
  if (scan_result.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
    // Not logged: one line per advertisement is more than the UART can carry
    this->process_scan_result_(scan_result);
    return;
  }
  ESP_LOGVV(TAG, "gap_scan_result - event %d", scan_result.search_evt);
  if (scan_result.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) {
    // Scan finished on its own
    if (this->scanner_state_ != ScannerState::RUNNING) {
      this->log_unexpected_state_("scan complete", ScannerState::RUNNING);
    }
    // Scan completed naturally, perform cleanup and transition to IDLE
    this->cleanup_scan_state_(false);
  }
}

void ESP32BLETracker::gap_scan_set_param_complete_(const esp_ble_gap_cb_param_t::ble_scan_param_cmpl_evt_param &param) {
  // Called from main loop context via gap_event_handler after being queued from BT task
  ESP_LOGV(TAG, "gap_scan_set_param_complete - status %d", param.status);
  this->scan_set_param_failed_ = param.status == ESP_BT_STATUS_DONE ? ESP_BT_STATUS_SUCCESS : param.status;
}

void ESP32BLETracker::gap_scan_start_complete_(const esp_ble_gap_cb_param_t::ble_scan_start_cmpl_evt_param &param) {
  // Called from main loop context via gap_event_handler after being queued from BT task
  ESP_LOGV(TAG, "gap_scan_start_complete - status %d", param.status);
  this->scan_start_failed_ = param.status;
  if (this->scanner_state_ != ScannerState::STARTING) {
    this->log_unexpected_state_("start complete", ScannerState::STARTING);
  }
#ifdef USE_ESP32_BLE_TRACKER_SAME_PERIOD_RESTART
  this->same_period_restart_ = false;  // the restarted part runs, or failed: reports go out again
#endif
  if (param.status == ESP_BT_STATUS_SUCCESS) {
    this->scan_start_fail_count_ = 0;
    this->set_scanner_state_(ScannerState::RUNNING);
  } else {
    this->set_scanner_state_(ScannerState::FAILED);
    if (this->scan_start_fail_count_ != std::numeric_limits<uint8_t>::max()) {
      this->scan_start_fail_count_++;
    }
  }
}

void ESP32BLETracker::gap_scan_stop_complete_(const esp_ble_gap_cb_param_t::ble_scan_stop_cmpl_evt_param &param) {
  // Called from main loop context via gap_event_handler after being queued from BT task
  // This allows us to safely transition to IDLE state and perform cleanup without race conditions
  ESP_LOGV(TAG, "gap_scan_stop_complete - status %d", param.status);
  if (this->scanner_state_ != ScannerState::STOPPING) {
    this->log_unexpected_state_("stop complete", ScannerState::STOPPING);
  }

  // Perform cleanup and transition to IDLE
  this->cleanup_scan_state_(true);
}

void ESP32BLETracker::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                          esp_ble_gattc_cb_param_t *param) {
#ifdef ESPHOME_ESP32_BLE_TRACKER_CLIENT_COUNT
  for (auto *client : this->clients_) {
    client->gattc_event_handler(event, gattc_if, param);
  }
#endif
}

void ESP32BLETracker::set_scanner_state_(ScannerState state) {
  this->scanner_state_ = state;
  this->state_version_++;
#ifdef USE_BLE_SCANNER_STATE_CALLBACK
  // The reported state: the stop and start inside a scan period that goes on stay RUNNING.
  if (this->scanner_state_callback_.is_set() && this->get_scanner_state() == state) {
    this->scanner_state_callback_.invoke(state);
  }
#endif
}

void ESP32BLETracker::dump_config() {
  ESP_LOGCONFIG(TAG, "BLE Tracker:");
  ESP_LOGCONFIG(TAG,
                "  Scan Duration: %" PRIu32 " s\n"
                "  Scan Interval: %.1f ms\n"
                "  Scan Window: %.1f ms\n"
                "  Scan Type: %s\n"
                "  Continuous Scanning: %s",
                this->scan_duration_, this->scan_interval_ * 0.625f, this->scan_window_ * 0.625f,
                this->scan_active_ ? "ACTIVE" : "PASSIVE", YESNO(this->scan_continuous_));
#ifdef USE_ESP32_BLE_TRACKER_SHORT_SCAN_WINDOW
  if (this->connection_scan_window_ != 0) {
    ESP_LOGCONFIG(TAG, "  Connection Scan Window: %.1f ms", this->connection_scan_window_ * 0.625f);
  }
#endif
#ifdef USE_ESP32_BLE_TRACKER_SCAN_PAUSE
  ESP_LOGCONFIG(TAG, "  Scan Pause: %u ms after %u ms", ESPHOME_ESP32_BLE_TRACKER_SCAN_PAUSE_PAUSE_MS,
                ESPHOME_ESP32_BLE_TRACKER_SCAN_PAUSE_SCAN_MS);
#endif
  ESP_LOGCONFIG(TAG,
                "  Scanner State: %s\n"
                "  Connecting: %d, discovered: %d, disconnecting: %d, active: %d",
                LOG_STR_ARG(ScannerStateStrings::get_log_str(this->scanner_state_)),
                this->client_state_counts_.connecting, this->client_state_counts_.discovered,
                this->client_state_counts_.disconnecting, this->client_state_counts_.active);
  if (this->scan_start_fail_count_) {
    ESP_LOGCONFIG(TAG, "  Scan Start Fail Count: %d", this->scan_start_fail_count_);
  }
#ifdef ESPHOME_ESP32_BLE_TRACKER_LISTENER_COUNT
  for (auto *listener : this->listeners_)
    listener->dump_child_config();
#endif
#ifdef ESPHOME_BLE_DEVICE_BASE_LISTENER_COUNT
  for (auto *listener : this->neutral_listeners_)
    listener->dump_child_config();
#endif
}

#ifdef USE_ESP32_BLE_DEVICE
void ESP32BLETracker::print_bt_device_info(const ESPBTDevice &device) {
  // Shared implementation in ble_device_base — identical output and per-period
  // MAC dedup on every tracker backend.
  this->discovered_log_.log_device(TAG, device);
}

// resolve_irk() is provided by ble_device_base (portable software AES).

#endif  // USE_ESP32_BLE_DEVICE

void ESP32BLETracker::process_scan_result_(const BLEScanResult &scan_result) {
  // Neutral raw-advertisement subscriber (the bluetooth_proxy path).
  if (this->raw_advertisement_callback_.is_set()) {
    ble_device_base::RawAdvertisement adv;
    adv.address = esp32_ble::ble_addr_to_uint64(scan_result.bda);
    adv.data = scan_result.ble_adv;
    adv.data_len = static_cast<uint16_t>(scan_result.adv_data_len) + scan_result.scan_rsp_len;
    adv.rssi = scan_result.rssi;
    adv.addr_type = scan_result.ble_addr_type;
    this->raw_advertisement_callback_.invoke(adv);
  }

  // Process parsed advertisements
  if (this->parse_advertisements_) {
#ifdef USE_ESP32_BLE_DEVICE
    ESPBTDevice device;
    // The historical ingest keeps the raw scan-result fields populated for
    // external components.
    device.parse_scan_rst(scan_result);

    bool found = false;
#ifdef ESPHOME_ESP32_BLE_TRACKER_LISTENER_COUNT
    for (auto *listener : this->listeners_) {
      if (listener->parse_device(device))
        found = true;
    }
#endif
#ifdef ESPHOME_BLE_DEVICE_BASE_LISTENER_COUNT
    for (auto *listener : this->neutral_listeners_) {
      if (listener->parse_device(device))
        found = true;
    }
#endif

#ifdef ESPHOME_ESP32_BLE_TRACKER_CLIENT_COUNT
    for (auto *client : this->clients_) {
      if (client->parse_device(device)) {
        found = true;
      }
    }
#endif

    if (!found && !this->scan_continuous_) {
      this->print_bt_device_info(device);
    }
#endif  // USE_ESP32_BLE_DEVICE
  }
}

void ESP32BLETracker::cleanup_scan_state_(bool is_stop_complete) {
  ESP_LOGV(TAG, "Scan %scomplete, set scanner state to IDLE.", is_stop_complete ? "stop " : "");
#ifdef USE_ESP32_BLE_DEVICE
  this->discovered_log_.clear();
#endif
  // Reset timeout state machine instead of cancelling scheduler timeout
  this->scan_timeout_state_ = ScanTimeoutState::INACTIVE;

  this->notify_scan_end_();

  this->set_scanner_state_(ScannerState::IDLE);
}

void ESP32BLETracker::notify_scan_end_() {
#ifdef USE_ESP32_BLE_TRACKER_SAME_PERIOD_RESTART
  // A stop inside a scan period that goes on.
  if (this->same_period_restart_)
    return;
#endif
#ifdef ESPHOME_ESP32_BLE_TRACKER_LISTENER_COUNT
  for (auto *listener : this->listeners_)
    listener->on_scan_end();
#endif
#ifdef ESPHOME_BLE_DEVICE_BASE_LISTENER_COUNT
  for (auto *listener : this->neutral_listeners_)
    listener->on_scan_end();
#endif
}

void ESP32BLETracker::handle_scanner_failure_() {
  this->stop_scan_();
  if (this->scan_start_fail_count_ == std::numeric_limits<uint8_t>::max()) {
    ESP_LOGE(TAG, "Scan could not restart after %d attempts, rebooting to restore stack (IDF)",
             std::numeric_limits<uint8_t>::max());
    App.reboot();
  }
  if (this->scan_start_failed_) {
    ESP_LOGE(TAG, "Scan start failed: %d", this->scan_start_failed_);
    this->scan_start_failed_ = ESP_BT_STATUS_SUCCESS;
  }
  if (this->scan_set_param_failed_) {
    ESP_LOGE(TAG, "Scan set param failed: %d", this->scan_set_param_failed_);
    this->scan_set_param_failed_ = ESP_BT_STATUS_SUCCESS;
  }
}

void ESP32BLETracker::try_promote_discovered_clients_() {
  // Only promote one discovered client to avoid multiple simultaneous connections. Start after the
  // last one promoted, so clients that keep asking (proxy retries) cannot hold the others out.
#ifdef ESPHOME_ESP32_BLE_TRACKER_CLIENT_COUNT
  const size_t count = this->clients_.size();
  for (size_t step = 1; step <= count; step++) {
    const size_t index = (this->last_promoted_ + step) % count;
    auto *client = this->clients_[index];
    if (client->state() != ClientState::DISCOVERED) {
      continue;
    }
    this->last_promoted_ = index;

    if (this->scanner_state_ == ScannerState::RUNNING) {
      ESP_LOGD(TAG, "Stopping scan to make connection");
      this->stop_scan_();
      // Don't wait for scan stop complete - promote immediately.
      // This is safe because ESP-IDF processes BLE commands sequentially through its internal mailbox queue.
      // This guarantees that the stop scan command will be fully processed before any subsequent connect command,
      // preventing race conditions or overlapping operations.
    }

    ESP_LOGD(TAG, "Promoting client to connect");
    // A connect ends the scan period a same-period restart was continuing.
    this->end_same_period_restart_();
    client->connect();
    break;
  }
#endif
}

void ESP32BLETracker::log_unexpected_state_(const char *operation, ScannerState expected_state) const {
  ESP_LOGE(TAG, "Unexpected state: %s on %s, expected: %s",
           LOG_STR_ARG(ScannerStateStrings::get_log_str(this->scanner_state_)), operation,
           LOG_STR_ARG(ScannerStateStrings::get_log_str(expected_state)));
}

#ifdef USE_ESP32_BLE_SOFTWARE_COEXISTENCE
// esp_coex_preference_set() is a stub in ESP-IDF's coexistence library on every target; the
// scheduler reads these BLE status bits instead.
#ifndef CONFIG_BT_CONTROLLER_DISABLED
static uint8_t coex_ble_priority_holds = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

// Calls the scheduler from IDF's private/esp_coexist_internal.h directly, as IDF's own BT controllers do;
// esp_coex_status_bit_set/clear() only add an argument check, with error strings in DRAM. If IDF renames
// these, the build fails and the public wrappers are the fallback.
void coex_ble_priority_acquire() {
#ifndef CONFIG_BT_CONTROLLER_DISABLED
  if (coex_ble_priority_holds++ == 0)
    coex_schm_status_bit_set(ESP_COEX_ST_TYPE_BLE, ESP_COEX_BLE_ST_MESH_CONFIG);
#endif
}

void coex_ble_priority_release() {
#ifndef CONFIG_BT_CONTROLLER_DISABLED
  if (coex_ble_priority_holds == 0)
    return;
  if (--coex_ble_priority_holds == 0)
    coex_schm_status_bit_clear(ESP_COEX_ST_TYPE_BLE, ESP_COEX_BLE_ST_MESH_CONFIG);
#endif
}
#endif

}  // namespace esphome::esp32_ble_tracker

#endif  // USE_ESP32
