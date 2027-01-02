#include "ble.h"

#ifdef USE_ESP32

#include "esphome/core/application.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#ifdef USE_ESP32_BLE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

#include "esphome/components/watchdog/watchdog.h"
#ifndef CONFIG_BT_CONTROLLER_DISABLED
#include <esp_bt.h>
#else
#include <cinttypes>
extern "C" {
#include <esp_hosted.h>
}
#include <eh_host_bt.h>
#include <esp_hosted_bt_host_stack.h>
#endif
#include <esp_bt_device.h>
#include <esp_bt_main.h>
#include <esp_gap_ble_api.h>
#ifdef CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY
#include <esp_gap_bt_api.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/FreeRTOSConfig.h>
#include <freertos/task.h>

#include <atomic>
#include <cstring>

#ifdef USE_ARDUINO
// Prevent Arduino from releasing BT memory at startup (esp32-hal-misc.c).
// Without this, esp_bt_controller_init() fails with ESP_ERR_INVALID_STATE.
// Arduino 3.x checks btInUse(); Arduino 4 only checks bleInUse().
extern "C" bool btInUse() { return true; }   // NOLINT(readability-identifier-naming)
extern "C" bool bleInUse() { return true; }  // NOLINT(readability-identifier-naming)
#endif

#if !defined(CONFIG_BT_CONTROLLER_DISABLED) && \
    (defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32S3))
// The ESP32-C3 and ESP32-S3 share one controller (lib_esp32c3_family, RivieraWaves link layer).
#define USE_ESP32_BLE_TERMINATE_PATCH
// Controller internals, reached through r_ip_funcs_p: a table btdm_controller_init() copies into RAM.
extern "C" {
extern void *r_ip_funcs_p;
const char *btdm_controller_get_compile_version();
uint8_t r_lld_con_terminate_max_evt_update(uint8_t link_id, uint8_t acked);
uint8_t *r_lld_con_cntl_pkt_info_get();
}
#endif

namespace esphome::esp32_ble {

ESPHOME_LOG_TAG(TAG, "esp32_ble");

#ifdef CONFIG_BT_BLE_ENABLED
// Advertisements and notifications arrive unasked and stop here, so the last slots keep room for state changes and
// replies; losing one of those (a scan stop, a link open or close) leaves the scanner or a client stuck until reboot.
// The reserve grows with the number of GATT clients (queue_reserve() in __init__.py); one more slot is for the
// event being handled, which keeps its pool entry until its callbacks return.
static constexpr uint8_t BULK_EVENT_QUEUE_LIMIT = MAX_BLE_QUEUE_SIZE - 2 - ESPHOME_ESP32_BLE_QUEUE_RESERVE;
#ifdef ESPHOME_ESP32_BLE_SCAN_WAKE_THRESHOLD
static_assert(BULK_EVENT_QUEUE_LIMIT > ESPHOME_ESP32_BLE_SCAN_WAKE_THRESHOLD,
              "scan wake must fire below the bulk limit");
#endif
#endif

#ifdef USE_ESP32_BLE_TERMINATE_PATCH
// The controller ends its terminate procedure after 6 connection events without an acknowledgement and reports
// the link closed. A peer using peripheral latency listens only every (latency + 1) events, so it can miss all
// six LL_TERMINATE_IND: it keeps the link and searches for the central at full receive current until its own
// supervision timeout. The Core spec keeps the procedure going until the acknowledgement or the supervision
// timeout; this does that, by holding the controller's no-acknowledgement count below its limit. A peer that
// never answers still ends the link at the supervision timeout.
static constexpr size_t TERMINATE_MAX_EVT_SLOT = 0x7dc / sizeof(void *);
static constexpr uint8_t TERMINATE_MAX_EVT = 5;  // the controller gives up once its count exceeds this

// Set while esp_bluedroid_disable() runs. The radio is going off, so a terminate whose acknowledgement was lost ends
// after the controller's 6 events again; waiting for the supervision timeout runs out Bluedroid's disable timers.
// uint8_t: atomic<bool> loads are out of line on Xtensa.
static std::atomic<uint8_t> s_terminate_patch_paused{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static uint8_t IRAM_ATTR terminate_until_acked(uint8_t link_id, uint8_t acked) {
  // Per link: [2] terminate in progress, [3] connection events without an acknowledgement.
  uint8_t *info = r_lld_con_cntl_pkt_info_get() + link_id * 4;
  if (s_terminate_patch_paused.load(std::memory_order_relaxed) == 0 && !acked && info[2] != 0 &&
      info[3] >= TERMINATE_MAX_EVT)
    info[3] = TERMINATE_MAX_EVT - 1;
  return r_lld_con_terminate_max_evt_update(link_id, acked);
}

// The controller builds whose r_lld_con_terminate_max_evt_update and r_lld_con_cntl_pkt_info_get the wrapper was
// checked against. The table slot alone does not prove the pkt_info layout, so an unknown build is left alone.
// btdm_controller_get_compile_version() is what ESP-IDF logs at init as "BT controller compile version [...]".
// Recheck on every ESP-IDF bump: add the new build once both functions are confirmed unchanged, or drop the patch once
// espressif/esp-idf#19189 is fixed.
static const char *const TERMINATE_PATCH_CONTROLLER_BUILDS[] = {
    "51d9dfd",  // ESP-IDF 5.5.5-5.5.6, Arduino 3.3.10-3.3.12
    "b7de11e",  // ESP-IDF 5.5.4, Arduino 3.3.8-3.3.9: both functions identical to 51d9dfd's
};

static void patch_terminate_until_acked() {
  auto **table = static_cast<void **>(r_ip_funcs_p);
  if (table == nullptr) {
    ESP_LOGW(TAG, "Controller layout not recognised; disconnects keep the controller's 6-event limit");
    return;
  }
  const char *build = btdm_controller_get_compile_version();
  bool known_build = false;
  for (const char *known : TERMINATE_PATCH_CONTROLLER_BUILDS)
    known_build = known_build || strcmp(build, known) == 0;
  if (!known_build) {
    // Expected after an ESP-IDF bump, and nothing a user can act on
    ESP_LOGD(TAG,
             "Controller build %s not checked for the terminate patch; disconnects keep the controller's 6-event limit",
             build);
    return;
  }
  if (table[TERMINATE_MAX_EVT_SLOT] == reinterpret_cast<void *>(&terminate_until_acked))
    return;  // already patched: the controller stayed enabled across a setup
  if (table[TERMINATE_MAX_EVT_SLOT] != reinterpret_cast<void *>(&r_lld_con_terminate_max_evt_update)) {
    ESP_LOGW(TAG, "Controller build %s has an unexpected terminate handler; terminate patch skipped", build);
    return;
  }
  table[TERMINATE_MAX_EVT_SLOT] = reinterpret_cast<void *>(&terminate_until_acked);
}
#endif

#ifdef CONFIG_BT_CONTROLLER_DISABLED
// Bringing up the remote BT controller issues synchronous RPCs to the
// co-processor with 5 second response timeouts, and the default task watchdog
// is also 5 seconds. If the co-processor firmware does not answer (for example
// factory firmware without Bluetooth support), the watchdog would reboot the
// device before the RPC could return an error, causing a boot loop. Raise the
// watchdog for the duration of the bring-up so failures surface as error
// returns instead. 60 seconds covers the worst case: transport reconnect
// (up to ~20s), version preflight (1s), the controller init retry window
// (5s of 5s RPCs), controller enable (5s) and the bluedroid host bring-up
// over the hosted HCI transport.
static constexpr uint32_t HOSTED_BT_WDT_TIMEOUT_MS = 60000;
#else
// With a link still open, esp_bluedroid_disable() takes about 1 s with the bluedroid_dm_disable.c wraps. It can
// block 5 s, then up to 1.5 s more, on the original ESP32 when the peer just went out of range, and on every chip
// without the wraps (PlatformIO). The default task watchdog is 5 s, too short for that.
static constexpr uint32_t DISMANTLE_WDT_TIMEOUT_MS = 10000;
#endif

// GAP event groups for deduplication across gap_event_handler and dispatch_gap_event_
#define GAP_SCAN_COMPLETE_EVENTS \
  case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT: \
  case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT: \
  case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT

#define GAP_ADV_COMPLETE_EVENTS \
  case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT: \
  case ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT: \
  case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT: \
  case ESP_GAP_BLE_SCAN_RSP_DATA_RAW_SET_COMPLETE_EVT: \
  case ESP_GAP_BLE_ADV_START_COMPLETE_EVT: \
  case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT

#define GAP_SECURITY_EVENTS \
  case ESP_GAP_BLE_AUTH_CMPL_EVT: \
  case ESP_GAP_BLE_SEC_REQ_EVT: \
  case ESP_GAP_BLE_PASSKEY_NOTIF_EVT: \
  case ESP_GAP_BLE_PASSKEY_REQ_EVT: \
  case ESP_GAP_BLE_NC_REQ_EVT

void ESP32BLE::setup() {
  global_ble = this;
#ifdef CONFIG_BT_BLE_ENABLED
  if (!this->ble_events_.slots_allocated() || !this->ble_event_pool_.slots_allocated()) {
    ESP_LOGE(TAG, "Event queue or pool slot allocation failed");
    this->mark_failed();
    return;
  }
#endif
  // Preferences opens NVS in app_main(); a zero handle means it could not be opened, even after an erase
  if (global_preferences->nvs_handle == 0) {
    ESP_LOGE(TAG, "NVS unavailable");
    this->mark_failed();
    return;
  }

#if defined(USE_ESP32_VARIANT_ESP32) && !defined(CONFIG_BT_CONTROLLER_DISABLED) && !defined(USE_ESP32_BLE_CLASSIC_BT)
  // Frees the 15 KB reserved for Bluetooth Classic; ESP-IDF refuses once the controller is initialized
  esp_err_t err = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Releasing Bluetooth Classic memory failed: %s", esp_err_to_name(err));
  }
#endif

  this->state_ = BLE_COMPONENT_STATE_DISABLED;
#ifdef USE_ESP32_BLE_SWITCH
  if (this->enabled_switch_ != nullptr) {
    // The switch's restore mode decides the boot state; enable_on_boot only applies to restore_mode: DISABLED
    this->enabled_switch_->restore(this->enable_on_boot_);
    return;
  }
#endif
  if (this->enable_on_boot_) {
    this->enable();
  }
}

// Queue the transition for loop(). A pending transition the other way is
// cancelled instead, since nothing was torn down or brought up yet; any other
// state is already there or on its way. The enabled switch, if any, is published with the requested state.
void ESP32BLE::request_state_(bool enable) {
  if (enable) {
    if (this->state_ == BLE_COMPONENT_STATE_DISABLED) {
      this->state_ = BLE_COMPONENT_STATE_ENABLE;
    } else if (this->state_ == BLE_COMPONENT_STATE_DISABLE) {
      this->state_ = BLE_COMPONENT_STATE_ACTIVE;
    }
  } else {
    if (this->state_ == BLE_COMPONENT_STATE_ACTIVE) {
      this->state_ = BLE_COMPONENT_STATE_DISABLE;
    } else if (this->state_ == BLE_COMPONENT_STATE_ENABLE) {
      this->state_ = BLE_COMPONENT_STATE_DISABLED;
    }
  }
#ifdef USE_ESP32_BLE_SWITCH
  PUBLISH_STATE(this->enabled_switch_, enable);
#endif
}

#ifdef USE_ESP32_BLE_ADVERTISING
void ESP32BLE::advertising_start() {
  this->advertising_init_();
  this->advertising_ref_count_++;
  this->advertising_refresh();
}

void ESP32BLE::advertising_stop() {
  if (this->advertising_ref_count_ == 0)
    return;
  this->advertising_ref_count_--;
  this->advertising_refresh();
}

void ESP32BLE::advertising_refresh() {
  if (this->advertising_ == nullptr || !this->is_active())
    return;
  // Advertise while any component still needs it, otherwise stop
  if (this->advertising_ref_count_ == 0) {
    this->advertising_->stop();
  } else {
    this->advertising_->request_start();
    App.wake_loop_threadsafe();
  }
}

void ESP32BLE::advertising_set_service_data(const std::vector<uint8_t> &data) {
  this->advertising_init_();
  this->advertising_->set_service_data(data);
  this->advertising_refresh();
}

void ESP32BLE::advertising_set_manufacturer_data(const std::vector<uint8_t> &data) {
  this->advertising_init_();
  this->advertising_->set_manufacturer_data(data);
  this->advertising_refresh();
}

void ESP32BLE::advertising_set_service_data_and_name(std::span<const uint8_t> data, bool include_name) {
  // This method atomically updates both service data and device name inclusion in BLE advertising.
  // When include_name is true, the device name is included in the advertising packet making it
  // visible to passive BLE scanners. When false, the name is only visible in scan response
  // (requires active scanning). This atomic operation ensures we only restart advertising once
  // when changing both properties, avoiding the brief gap that would occur with separate calls.

  this->advertising_init_();

  if (include_name) {
    // When including name, clear service data first to avoid packet overflow
    this->advertising_->set_service_data(std::span<const uint8_t>{});
    this->advertising_->set_include_name(true);
  } else {
    // When including service data, clear name first to avoid packet overflow
    this->advertising_->set_include_name(false);
    this->advertising_->set_service_data(data);
  }

  this->advertising_refresh();
}

void ESP32BLE::advertising_register_raw_advertisement_callback(std::function<void(bool)> &&callback) {
  this->advertising_init_();
  this->advertising_->register_raw_advertisement_callback(std::move(callback));
}

void ESP32BLE::advertising_add_service_uuid(ESPBTUUID uuid) {
  this->advertising_init_();
  this->advertising_->add_service_uuid(uuid);
  this->advertising_refresh();
}

void ESP32BLE::advertising_set_priority_uuid(ESPBTUUID uuid) {
  this->advertising_init_();
  this->advertising_->set_priority_uuid(uuid);
}

void ESP32BLE::advertising_clear_priority_uuid() {
  if (this->advertising_ != nullptr)
    this->advertising_->clear_priority_uuid();
}

void ESP32BLE::advertising_remove_service_uuid(ESPBTUUID uuid) {
  this->advertising_init_();
  this->advertising_->remove_service_uuid(uuid);
  this->advertising_refresh();
}
#endif

#ifdef USE_ESP32_BLE_ADVERTISING
void ESP32BLE::advertising_init_() {
  if (this->advertising_ != nullptr)
    return;
  this->advertising_ = new BLEAdvertising(this->advertising_cycle_time_);  // NOLINT(cppcoreguidelines-owning-memory)

  this->advertising_->set_appearance(this->appearance_);
}
#endif

const char *ESP32BLE::device_name(char *buffer) const {
  if (this->name_ != nullptr) {
    if (!Application::is_name_add_mac_suffix_enabled())
      return this->name_;
    // Last 6 characters of the 12 character MAC address string
    constexpr size_t mac_address_suffix_len = 6;
    char mac_addr[MAC_ADDRESS_BUFFER_SIZE];
    get_mac_address_into_buffer(mac_addr);
    make_name_with_suffix_to(buffer, DEVICE_NAME_BUFFER_SIZE, this->name_, strlen(this->name_), '-',
                             mac_addr + mac_address_suffix_len, mac_address_suffix_len);
    return buffer;
  }
  const auto &app_name = App.get_name();
  truncate_name_to(buffer, DEVICE_NAME_BUFFER_SIZE, app_name.c_str(), app_name.length(),
                   Application::is_name_add_mac_suffix_enabled() ? MAC_ADDRESS_SUFFIX_WITH_SEPARATOR_LEN : 0);
  return buffer;
}

bool ESP32BLE::ble_setup_() {
  esp_err_t err;
#ifdef CONFIG_BT_CONTROLLER_DISABLED
  watchdog::WatchdogManager wdt(HOSTED_BT_WDT_TIMEOUT_MS);
#endif
#ifndef CONFIG_BT_CONTROLLER_DISABLED
  if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_ENABLED) {
    // start bt controller
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE) {
      esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
      err = esp_bt_controller_init(&cfg);
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_bt_controller_init failed: %s", esp_err_to_name(err));
        return false;
      }
      while (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE)
        ;
    }
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED) {
#if defined(CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY)
      err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
#elif defined(USE_ESP32_BLE_CLASSIC_BT)
      err = esp_bt_controller_enable(ESP_BT_MODE_BTDM);
#else
      err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
#endif
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_bt_controller_enable failed: %s", esp_err_to_name(err));
        return false;
      }
    }
    if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_ENABLED) {
      ESP_LOGE(TAG, "esp bt controller enable failed");
      return false;
    }
  }
#ifdef USE_ESP32_BLE_TERMINATE_PATCH
  patch_terminate_until_acked();
#endif
#else
  if (esp_hosted_connect_to_slave() != ESP_OK) {  // NOLINT
    ESP_LOGE(TAG, "Co-processor transport failed; BLE disabled");
    return false;
  }

  // Fast preflight (1 second RPC timeout): verifies the co-processor answers
  // RPCs at all before the 5 second timeout BT controller RPCs below.
  esp_hosted_coprocessor_fwver_t fw_ver{};
  if (esp_hosted_get_coprocessor_fwversion(&fw_ver) != ESP_OK) {
    ESP_LOGE(TAG, "Co-processor not responding; BLE disabled. Update its firmware with the esp32_hosted "
                  "update component");
    return false;
  }
  ESP_LOGD(TAG, "Co-processor firmware %" PRIu32 ".%" PRIu32 ".%" PRIu32, fw_ver.major1, fw_ver.minor1, fw_ver.patch1);

  // Not the library's bring-up: its retry loop can block for minutes on a silent co-processor
  err = eh_host_bt_controller_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG,
             "BT controller init failed; co-processor firmware %" PRIu32 ".%" PRIu32 ".%" PRIu32
             " may lack BT support. Update it with the esp32_hosted update component; BLE disabled",
             fw_ver.major1, fw_ver.minor1, fw_ver.patch1);
    return false;
  }
  err = eh_host_bt_controller_enable();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "BT controller enable failed: %s; BLE disabled", esp_err_to_name(err));
    return false;
  }

  esp_hosted_bt_host_stack_cfg_t bt_cfg{};
  bt_cfg.stack = ESP_HOSTED_BT_HOST_STACK_BLUEDROID;
  bt_cfg.bring_up_controller = false;
  if (esp_hosted_bt_host_stack_setup(&bt_cfg) != ESP_OK) {
    ESP_LOGE(TAG, "BT host stack setup failed; BLE disabled");
    return false;
  }
#endif

  // The Classic profile may have already brought up the shared host.
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_UNINITIALIZED) {
    err = esp_bluedroid_init();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_bluedroid_init failed: %d", err);
      return false;
    }
  }
  if (esp_bluedroid_get_status() != ESP_BLUEDROID_STATUS_ENABLED) {
    err = esp_bluedroid_enable();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_bluedroid_enable failed: %d", err);
      return false;
    }
  }

#ifdef ESPHOME_ESP32_BLE_GAP_EVENT_HANDLER_COUNT
  err = esp_ble_gap_register_callback(ESP32BLE::gap_event_handler);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gap_register_callback failed: %d", err);
    return false;
  }
#endif

#if defined(USE_ESP32_BLE_SERVER) && defined(ESPHOME_ESP32_BLE_GATTS_EVENT_HANDLER_COUNT)
  err = esp_ble_gatts_register_callback(ESP32BLE::gatts_event_handler);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gatts_register_callback failed: %d", err);
    return false;
  }
#endif

#if defined(USE_ESP32_BLE_CLIENT) && defined(ESPHOME_ESP32_BLE_GATTC_EVENT_HANDLER_COUNT)
  err = esp_ble_gattc_register_callback(ESP32BLE::gattc_event_handler);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gattc_register_callback failed: %d", err);
    return false;
  }
#endif

  char name_buffer[DEVICE_NAME_BUFFER_SIZE];
  const char *device_name = this->device_name(name_buffer);
#ifdef CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY
  err = esp_bt_gap_set_device_name(device_name);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_bt_gap_set_device_name failed: %d", err);
    return false;
  }
#else
  err = esp_ble_gap_set_device_name(device_name);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gap_set_device_name failed: %d", err);
    return false;
  }

  err = esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &(this->io_cap_), sizeof(esp_ble_io_cap_t));
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gap_set_security_param iocap_mode failed: %d", err);
    return false;
  }

#ifdef ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS
  if (this->max_key_size_) {
    err = esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &(this->max_key_size_), sizeof(uint8_t));
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_ble_gap_set_security_param max_key_size failed: %d", err);
      return false;
    }
  }

  if (this->min_key_size_) {
    err = esp_ble_gap_set_security_param(ESP_BLE_SM_MIN_KEY_SIZE, &(this->min_key_size_), sizeof(uint8_t));
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_ble_gap_set_security_param min_key_size failed: %d", err);
      return false;
    }
  }

  if (this->auth_req_mode_) {
    err = esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &(this->auth_req_mode_.value()),
                                         sizeof(esp_ble_auth_req_t));
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_ble_gap_set_security_param authen_req_mode failed: %d", err);
      return false;
    }
  }
#endif  // ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS

  // BLE takes some time to be fully set up, 200ms should be more than enough
  delay(200);  // NOLINT
#endif

  return true;
}

bool ESP32BLE::ble_dismantle_() {
#ifdef CONFIG_BT_CONTROLLER_DISABLED
  // Same 5 second RPCs as the bring-up path; see HOSTED_BT_WDT_TIMEOUT_MS
  watchdog::WatchdogManager wdt(HOSTED_BT_WDT_TIMEOUT_MS);
#else
  watchdog::WatchdogManager wdt(DISMANTLE_WDT_TIMEOUT_MS);
#endif
#ifdef USE_ESP32_BLE_TERMINATE_PATCH
  s_terminate_patch_paused.store(1, std::memory_order_relaxed);
#endif
  esp_err_t err = esp_bluedroid_disable();
#ifdef USE_ESP32_BLE_TERMINATE_PATCH
  s_terminate_patch_paused.store(0, std::memory_order_relaxed);
#endif
  if (err != ESP_OK) {
    // ESP_ERR_INVALID_STATE means Bluedroid is already disabled, which is fine
    if (err != ESP_ERR_INVALID_STATE) {
      ESP_LOGE(TAG, "esp_bluedroid_disable failed: %d", err);
      return false;
    }
    ESP_LOGD(TAG, "Already disabled");
  }
  err = esp_bluedroid_deinit();
  if (err != ESP_OK) {
    // ESP_ERR_INVALID_STATE means Bluedroid is already deinitialized, which is fine
    if (err != ESP_ERR_INVALID_STATE) {
      ESP_LOGE(TAG, "esp_bluedroid_deinit failed: %d", err);
      return false;
    }
    ESP_LOGD(TAG, "Already deinitialized");
  }

#ifndef CONFIG_BT_CONTROLLER_DISABLED
  if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE) {
    // stop bt controller
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) {
      err = esp_bt_controller_disable();
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_bt_controller_disable failed: %s", esp_err_to_name(err));
        return false;
      }
      while (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED)
        ;
    }
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED) {
      err = esp_bt_controller_deinit();
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_bt_controller_deinit failed: %s", esp_err_to_name(err));
        return false;
      }
    }
    if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE) {
      ESP_LOGE(TAG, "esp bt controller disable failed");
      return false;
    }
  }
#else
  if (esp_hosted_bt_host_stack_teardown() != ESP_OK) {
    ESP_LOGE(TAG, "esp_hosted_bt_host_stack_teardown failed");
    return false;
  }
#endif
  return true;
}

void ESP32BLE::loop() {
  if (this->state_ != BLE_COMPONENT_STATE_ACTIVE) {
    this->loop_handle_state_transition_not_active_();
    return;
  }

#ifdef CONFIG_BT_BLE_ENABLED
  PooledBLEEvent *pooled = this->ble_events_.pop();
  if (pooled == nullptr) {
    this->advertising_loop_();
    return;
  }

  // Bound the pass so loop() returns; the rest waits for the next pass and a full queue counts drops
  uint8_t budget = MAX_EVENTS_PER_LOOP;
  do {
#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS
    // Handle a copy: the pooled event may be in 32-bit-only IRAM. The copy owns any heap data.
    BLEEvent event_copy(*pooled);
    BLEEvent *ble_event = &event_copy;
#else
    BLEEvent *ble_event = pooled;
#endif
    switch (ble_event->type_) {
#if defined(USE_ESP32_BLE_SERVER) && defined(ESPHOME_ESP32_BLE_GATTS_EVENT_HANDLER_COUNT)
      case BLEEvent::GATTS: {
        esp_gatts_cb_event_t event = ble_event->event_.gatts.gatts_event;
        esp_gatt_if_t gatts_if = ble_event->event_.gatts.gatts_if;
        esp_ble_gatts_cb_param_t *param = &ble_event->event_.gatts.gatts_param;
        ESP_LOGV(TAG, "gatts_event [esp_gatt_if: %d] - %d", gatts_if, event);
#ifdef USE_ESP32_BLE_ADVERTISING
        // A peripheral connect stops advertising, so drop a queued send; a handler that wants more refreshes again
        if (event == ESP_GATTS_CONNECT_EVT && param->connect.link_role == 1)
          this->advertising_cancel_start_();
#endif
        this->gatts_event_callbacks_.call(event, gatts_if, param);
        break;
      }
#endif
#if defined(USE_ESP32_BLE_CLIENT) && defined(ESPHOME_ESP32_BLE_GATTC_EVENT_HANDLER_COUNT)
      case BLEEvent::GATTC: {
        esp_gattc_cb_event_t event = ble_event->event_.gattc.gattc_event;
        esp_gatt_if_t gattc_if = ble_event->event_.gattc.gattc_if;
        esp_ble_gattc_cb_param_t *param = &ble_event->event_.gattc.gattc_param;
        ESP_LOGV(TAG, "gattc_event [esp_gatt_if: %d] - %d", gattc_if, event);
        this->gattc_event_callbacks_.call(event, gattc_if, param);
        break;
      }
#endif
      case BLEEvent::GAP: {
        esp_gap_ble_cb_event_t gap_event = ble_event->event_.gap.gap_event;
        switch (gap_event) {
          case ESP_GAP_BLE_SCAN_RESULT_EVT:
#ifdef ESPHOME_ESP32_BLE_GAP_SCAN_EVENT_HANDLER_COUNT
            this->gap_scan_event_callbacks_.call(ble_event->scan_result());
#endif
            break;

          // Scan complete events
          GAP_SCAN_COMPLETE_EVENTS:
          // Advertising complete events
          GAP_ADV_COMPLETE_EVENTS:
          // RSSI complete event
          case ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT:
          // Security events
          GAP_SECURITY_EVENTS:
            ESP_LOGV(TAG, "gap_event_handler - %d", gap_event);
#ifdef ESPHOME_ESP32_BLE_GAP_EVENT_HANDLER_COUNT
            {
              esp_ble_gap_cb_param_t *param = NULL;
              // clang-format off
              switch (gap_event) {
                // All three scan complete events have the same structure with just status
                // The scan_complete struct matches ESP-IDF's layout exactly, so this reinterpret_cast is safe
                // This is verified at compile-time by static_assert checks in ble_event.h
                // The struct already contains our copy of the status (copied in BLEEvent constructor)
                GAP_SCAN_COMPLETE_EVENTS:
                  param = reinterpret_cast<esp_ble_gap_cb_param_t *>(&ble_event->event_.gap.scan_complete);
                  break;

                // All advertising complete events have the same structure with just status
                GAP_ADV_COMPLETE_EVENTS:
                  param = reinterpret_cast<esp_ble_gap_cb_param_t *>(&ble_event->event_.gap.adv_complete);
                  break;

                case ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT:
                  param = reinterpret_cast<esp_ble_gap_cb_param_t *>(&ble_event->event_.gap.read_rssi_complete);
                  break;

                GAP_SECURITY_EVENTS:
                  param = reinterpret_cast<esp_ble_gap_cb_param_t *>(&ble_event->event_.gap.security);
                  break;

                default:
                  break;
              }
              // clang-format on
              // Dispatch to all registered handlers
              this->gap_event_callbacks_.call(gap_event, param);
            }
#endif
            break;

          default:
            // Unknown/unhandled event
            ESP_LOGW(TAG, "Unhandled GAP event type in loop: %d", gap_event);
            break;
        }
        break;
      }
      default:
        break;
    }
    // Return the event to the pool
    this->ble_event_pool_.release(pooled);
  } while (--budget != 0 && (pooled = this->ble_events_.pop()) != nullptr);
  // Stopped by the budget: run the next pass now, not after loop_interval
  if (budget == 0)
    App.wake_loop_threadsafe();

  // Log dropped events - only reachable when events were processed.
  // Drops only occur when the queue is (nearly) full, and only this loop drains it,
  // so if the first pop() returned nullptr above we can skip this check (saves a memw).
  uint16_t dropped = this->ble_events_.get_and_reset_dropped_count();
  if (dropped > 0) {
    ESP_LOGW(TAG, "Dropped %u BLE events due to buffer overflow", dropped);
  }
#ifdef USE_ESP32_BLE_ADVERTISING
  // A budget-cut pass can leave queued connection events that cancel a pending advertising start; wait
  // until the events queued when it was requested have drained, but no longer, so a flood cannot starve it
  if (budget == 0 && this->advertising_start_pending_() &&
      this->advertising_deferred_passes_++ < FULL_QUEUE_DRAIN_PASSES)
    return;
#endif
  // After the events, so refreshes they trigger go out in this pass
  this->advertising_loop_();
#endif
}

void ESP32BLE::loop_handle_state_transition_not_active_() {
  // Caller ensures state_ != ACTIVE
  if (this->state_ == BLE_COMPONENT_STATE_DISABLE) {
    ESP_LOGD(TAG, "Disabling");

#ifdef ESPHOME_ESP32_BLE_BLE_STATUS_EVENT_HANDLER_COUNT
    this->ble_status_event_callbacks_.call();
#endif

    if (!ble_dismantle_()) {
      ESP_LOGE(TAG, "Could not be dismantled");
      this->mark_failed();
      return;
    }
#ifdef CONFIG_BT_BLE_ENABLED
    this->drain_ble_events_();
#endif
#ifdef USE_ESP32_BLE_ADVERTISING
    this->advertising_cancel_start_();
#endif
    // A status callback may have asked for BLE back; the stack is down now, so
    // that request becomes a bring-up.
    this->state_ =
        this->state_ == BLE_COMPONENT_STATE_ACTIVE ? BLE_COMPONENT_STATE_ENABLE : BLE_COMPONENT_STATE_DISABLED;
  } else if (this->state_ == BLE_COMPONENT_STATE_ENABLE) {
    ESP_LOGD(TAG, "Enabling");
    this->state_ = BLE_COMPONENT_STATE_OFF;

    if (!ble_setup_()) {
      ESP_LOGE(TAG, "Could not be set up");
      this->mark_failed();
      return;
    }

    this->state_ = BLE_COMPONENT_STATE_ACTIVE;
#ifdef USE_ESP32_BLE_ADVERTISING
    // Requests made before the stack was up (or before it was re-enabled) take effect now
    this->advertising_refresh();
#endif
  }
}

#ifdef CONFIG_BT_BLE_ENABLED
// Helper function to load new event data based on type
void load_ble_event(BLEEvent *event, esp_gap_ble_cb_event_t e, esp_ble_gap_cb_param_t *p) {
  event->load_gap_event(e, p);
}

#ifdef USE_ESP32_BLE_CLIENT
void load_ble_event(BLEEvent *event, esp_gattc_cb_event_t e, esp_gatt_if_t i, esp_ble_gattc_cb_param_t *p) {
  event->load_gattc_event(e, i, p);
}
#endif

#ifdef USE_ESP32_BLE_SERVER
void load_ble_event(BLEEvent *event, esp_gatts_cb_event_t e, esp_gatt_if_t i, esp_ble_gatts_cb_param_t *p) {
  event->load_gatts_event(e, i, p);
}
#endif

#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS
// A pooled event in 32-bit-only IRAM: built in ordinary RAM and copied in whole words
void load_ble_event(BLEEventWords *event, esp_gap_ble_cb_event_t e, esp_ble_gap_cb_param_t *p) {
  BLEEvent::pool_gap_event(*event, e, p);
}

#ifdef USE_ESP32_BLE_CLIENT
void load_ble_event(BLEEventWords *event, esp_gattc_cb_event_t e, esp_gatt_if_t i, esp_ble_gattc_cb_param_t *p) {
  BLEEvent built(e, i, p);
  built.move_to(*event);
}
#endif

#ifdef USE_ESP32_BLE_SERVER
void load_ble_event(BLEEventWords *event, esp_gatts_cb_event_t e, esp_gatt_if_t i, esp_ble_gatts_cb_param_t *p) {
  BLEEvent built(e, i, p);
  built.move_to(*event);
}
#endif
#endif  // USE_ESP32_BLE_WORD_ONLY_EVENTS

void ESP32BLE::count_dropped_event() { global_ble->ble_events_.increment_dropped_count(); }

bool ESP32BLE::bulk_event_dropped(size_t queued) {
  if (queued < BULK_EVENT_QUEUE_LIMIT)
    return false;
  ESP32BLE::count_dropped_event();
  // The queue is near full: make sure a sleeping loop drains it
  App.wake_loop_threadsafe();
  return true;
}

template<typename... Args> void enqueue_ble_event(Args... args) {
  // Allocate an event from the pool
  PooledBLEEvent *event = global_ble->ble_event_pool_.allocate();
  if (event == nullptr) {
    // No events available - queue is full or we're out of memory
    ESP32BLE::count_dropped_event();
    return;
  }

  // Load new event data (replaces previous event)
  load_ble_event(event, args...);

  // Push the event to the queue
  // Push always succeeds: pool is sized to queue capacity (N-1), so if
  // allocate() returned non-null, the queue is guaranteed to have room.
  global_ble->ble_events_.push(event);
}

// Explicit template instantiations for the friend function
template void enqueue_ble_event(esp_gap_ble_cb_event_t, esp_ble_gap_cb_param_t *);
#ifdef USE_ESP32_BLE_SERVER
template void enqueue_ble_event(esp_gatts_cb_event_t, esp_gatt_if_t, esp_ble_gatts_cb_param_t *);
#endif
#ifdef USE_ESP32_BLE_CLIENT
template void enqueue_ble_event(esp_gattc_cb_event_t, esp_gatt_if_t, esp_ble_gattc_cb_param_t *);
#endif

void ESP32BLE::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  switch (event) {
    // Queue GAP events that components need to handle
    // Scanning events - used by esp32_ble_tracker
    case ESP_GAP_BLE_SCAN_RESULT_EVT: {
      // Scan completion arrives here too (INQ_CMPL); only advertisements give way
      if (param->scan_rst.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT) {
        enqueue_ble_event(event, param);
        return;
      }
      const size_t queued = global_ble->ble_events_.size();
      if (bulk_event_dropped(queued))
        return;
      enqueue_ble_event(event, param);
#ifdef ESPHOME_ESP32_BLE_SCAN_WAKE_THRESHOLD
      // A consumer's batch is full: wake the loop instead of waiting out its sleep
      if (queued + 1 == ESPHOME_ESP32_BLE_SCAN_WAKE_THRESHOLD)
        App.wake_loop_threadsafe();
#endif
      return;
    }
    GAP_SCAN_COMPLETE_EVENTS:
    // Advertising events - used by esp32_ble_beacon and esp32_ble server
    GAP_ADV_COMPLETE_EVENTS:
    // Connection events - used by ble_client
    case ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT:
      enqueue_ble_event(event, param);
      return;

    // Security events - used by ble_client and bluetooth_proxy
    // These are rare but interactive (pairing/bonding), so notify immediately
    GAP_SECURITY_EVENTS:
      enqueue_ble_event(event, param);
      // Wake up main loop to process security event immediately
      App.wake_loop_threadsafe();
      return;

    // Log the result of connection parameter updates: a peer can reject or
    // never answer an update, and without this the link silently stays on the
    // old parameters (visible only as unexplained supervision timeouts).
    case ESP_GAP_BLE_UPDATE_CONN_PARAMS_EVT: {
      // A peer can keep asking for parameters it then rejects: warn once per peer, repeats are
      // verbose until an update succeeds or it disconnects.
      const auto &update = param->update_conn_params;
      if (update.status != ESP_BT_STATUS_SUCCESS) {
        char mac_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
        format_mac_addr_upper(update.bda, mac_s);
        if (global_ble->conn_param_failed_slot_(update.bda) != nullptr) {
          ESP_LOGV(TAG, "[%s] Conn param update failed again, status=%d", mac_s, update.status);
        } else {
          // The requested range is 0 when the peer asked through the link layer instead of L2CAP
          ESP_LOGW(TAG,
                   "[%s] Conn param update failed, status=%d, requested interval=%u-%u, current interval=%u "
                   "latency=%u timeout=%u (x1.25ms, x10ms)",
                   mac_s, update.status, update.min_int, update.max_int, update.conn_int, update.latency,
                   update.timeout);
          static constexpr esp_bd_addr_t FREE{};
          uint8_t *slot = global_ble->conn_param_failed_slot_(FREE);
          if (slot != nullptr)
            memcpy(slot, update.bda, sizeof(esp_bd_addr_t));
        }
      } else {
        global_ble->forget_conn_param_failure_(update.bda);
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
        char mac_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
        format_mac_addr_upper(update.bda, mac_s);
        ESP_LOGV(TAG, "[%s] Conn params updated: interval=%u (x1.25ms) latency=%u timeout=%u (x10ms)", mac_s,
                 update.conn_int, update.latency, update.timeout);
#endif
      }
      return;
    }

    // Ignore these GAP events as they are not relevant for our use case
    case ESP_GAP_BLE_KEY_EVT:
    case ESP_GAP_BLE_SET_PKT_LENGTH_COMPLETE_EVT:
    case ESP_GAP_BLE_PHY_UPDATE_COMPLETE_EVT:       // BLE 5.0 PHY update complete
    case ESP_GAP_BLE_CHANNEL_SELECT_ALGORITHM_EVT:  // BLE 5.0 channel selection algorithm
    case ESP_GAP_BLE_LOCAL_IR_EVT:                  // Local identity root key generated at security init
    case ESP_GAP_BLE_LOCAL_ER_EVT:                  // Local encryption root key generated at security init
    case ESP_GAP_BLE_SET_RPA_TIMEOUT_COMPLETE_EVT:  // Private address timeout set by Bluedroid on every enable
      return;

    default:
      break;
  }
  ESP_LOGW(TAG, "Ignoring unexpected GAP event type: %d", event);
}

#ifdef USE_ESP32_BLE_SERVER
void ESP32BLE::gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                                   esp_ble_gatts_cb_param_t *param) {
  if (event == ESP_GATTS_DISCONNECT_EVT)
    global_ble->forget_conn_param_failure_(param->disconnect.remote_bda);
  enqueue_ble_event(event, gatts_if, param);
  // Wake up main loop to process GATT event immediately
  App.wake_loop_threadsafe();
}
#endif

#ifdef USE_ESP32_BLE_CLIENT
void ESP32BLE::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                   esp_ble_gattc_cb_param_t *param) {
  if (event == ESP_GATTC_DISCONNECT_EVT) {
    global_ble->forget_conn_param_failure_(param->disconnect.remote_bda);
  } else if (event == ESP_GATTC_NOTIFY_EVT && bulk_event_dropped(global_ble->ble_events_.size())) {
    // Indications too: Bluedroid confirms them before this callback, so a slow loop never holds the peer back
    return;
  }
  enqueue_ble_event(event, gattc_if, param);
  // Wake up main loop to process GATT event immediately
  App.wake_loop_threadsafe();
}
#endif

uint8_t *ESP32BLE::conn_param_failed_slot_(const uint8_t *bda) {
  for (auto &slot : this->conn_param_failed_bdas_) {
    if (memcmp(slot, bda, sizeof(esp_bd_addr_t)) == 0)
      return slot;
  }
  return nullptr;
}

void ESP32BLE::forget_conn_param_failure_(const uint8_t *bda) {
  uint8_t *slot = this->conn_param_failed_slot_(bda);
  if (slot != nullptr)
    memset(slot, 0, sizeof(esp_bd_addr_t));
}

#endif  // CONFIG_BT_BLE_ENABLED

void ESP32BLE::get_mac_msb_first(uint8_t out[MAC_ADDRESS_SIZE]) const {
  // The running stack owns the address (on hosted controllers it lives in
  // the remote chip's efuse); null before init becomes all-zero.
  const uint8_t *mac = esp_bt_dev_get_address();
  if (mac != nullptr) {
    memcpy(out, mac, MAC_ADDRESS_SIZE);
  } else {
    memset(out, 0, MAC_ADDRESS_SIZE);
  }
}

float ESP32BLE::get_setup_priority() const { return setup_priority::BLUETOOTH; }

void ESP32BLE::dump_config() {
  uint8_t mac_address[MAC_ADDRESS_SIZE];
  this->get_mac_msb_first(mac_address);
  if (mac_address_is_valid(mac_address)) {
    char mac_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(mac_address, mac_s);
#ifdef CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY
    ESP_LOGCONFIG(TAG, "Bluetooth Classic:\n  MAC address: %s", mac_s);
#else
    const char *io_capability_s;
    switch (this->io_cap_) {
      case ESP_IO_CAP_OUT:
        io_capability_s = "display_only";
        break;
      case ESP_IO_CAP_IO:
        io_capability_s = "display_yes_no";
        break;
      case ESP_IO_CAP_IN:
        io_capability_s = "keyboard_only";
        break;
      case ESP_IO_CAP_NONE:
        io_capability_s = "none";
        break;
      case ESP_IO_CAP_KBDISP:
        io_capability_s = "keyboard_display";
        break;
      default:
        io_capability_s = "invalid";
        break;
    }

    ESP_LOGCONFIG(TAG,
                  "BLE:\n"
                  "  MAC address: %s\n"
                  "  IO Capability: %s",
                  mac_s, io_capability_s);
#ifdef USE_ESP32_BLE_PSRAM
    ESP_LOGCONFIG(TAG, "  PSRAM BLE allocation: enabled");
#endif

#ifdef ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS
    const char *auth_req_mode_s = "<default>";
    if (this->auth_req_mode_) {
      switch (this->auth_req_mode_.value()) {
        case AUTH_REQ_NO_BOND:
          auth_req_mode_s = "no_bond";
          break;
        case AUTH_REQ_BOND:
          auth_req_mode_s = "bond";
          break;
        case AUTH_REQ_MITM:
          auth_req_mode_s = "mitm";
          break;
        case AUTH_REQ_BOND_MITM:
          auth_req_mode_s = "bond_mitm";
          break;
        case AUTH_REQ_SC_ONLY:
          auth_req_mode_s = "sc_only";
          break;
        case AUTH_REQ_SC_BOND:
          auth_req_mode_s = "sc_bond";
          break;
        case AUTH_REQ_SC_MITM:
          auth_req_mode_s = "sc_mitm";
          break;
        case AUTH_REQ_SC_MITM_BOND:
          auth_req_mode_s = "sc_mitm_bond";
          break;
      }
    }

    ESP_LOGCONFIG(TAG, "  Auth Req Mode: %s", auth_req_mode_s);
    if (this->max_key_size_ && this->min_key_size_) {
      ESP_LOGCONFIG(TAG, "  Key Size: %u - %u", this->min_key_size_, this->max_key_size_);
    } else if (this->max_key_size_) {
      ESP_LOGCONFIG(TAG, "  Key Size: <default> - %u", this->max_key_size_);
    } else if (this->min_key_size_) {
      ESP_LOGCONFIG(TAG, "  Key Size: %u - <default>", this->min_key_size_);
    }
#endif  // ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS
#endif  // CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY
  } else {
    ESP_LOGCONFIG(TAG, "Bluetooth stack is not enabled");
  }
#ifdef USE_ESP32_BLE_SWITCH
  LOG_SWITCH("  ", "Enabled switch", this->enabled_switch_);
#endif
}

ESP32BLE *global_ble = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef CONFIG_BT_BLE_ENABLED
// ESP32 ABI sizes of the event layout; here rather than in ble_event.h, which the host tests compile against
// 64-bit doubles of the IDF types
static_assert(sizeof(esp_ble_gattc_cb_param_t) == GATTC_PARAM_SIZE, "GATTC param size unexpected");
static_assert(sizeof(esp_ble_gatts_cb_param_t) == GATTS_PARAM_SIZE, "GATTS param size unexpected");
// The gap member in the union should be 80 bytes (including the gap_event enum)
static_assert(sizeof(decltype(((BLEEvent *) nullptr)->event_.gap)) <= 80, "gap_event struct has grown beyond 80 bytes");
// GATTC and GATTS fit in GAP, so the union size is set by GAP (the most common event type)
static_assert(sizeof(decltype(((BLEEvent *) nullptr)->event_.gattc)) <=
                  sizeof(decltype(((BLEEvent *) nullptr)->event_.gap)),
              "gattc_event struct exceeds gap_event size - union size would increase");
static_assert(sizeof(decltype(((BLEEvent *) nullptr)->event_.gatts)) <=
                  sizeof(decltype(((BLEEvent *) nullptr)->event_.gap)),
              "gatts_event struct exceeds gap_event size - union size would increase");
static_assert(sizeof(BLEEvent) == 84, "a BLEEvent is 21 words; update BLE_EVENT_SIZE in esp32_ble/__init__.py");
#endif

}  // namespace esphome::esp32_ble

#endif
