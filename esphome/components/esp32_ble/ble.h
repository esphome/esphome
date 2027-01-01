#pragma once

#include "esphome/core/defines.h"  // Must be included before conditional includes

#include "ble_uuid.h"
#include "ble_scan_result.h"
#ifdef USE_ESP32_BLE_ADVERTISING
#include "ble_advertising.h"
#endif

#include <functional>
#include <span>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#ifdef USE_ESP32_BLE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

#include "ble_event.h"
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/event_pool.h"

#ifdef USE_ESP32

#include <esp_gap_ble_api.h>
#include <esp_gattc_api.h>
#include <esp_gatts_api.h>

namespace esphome::esp32_ble {

// Set by esp32_ble/__init__.py
static constexpr uint8_t MAX_BLE_QUEUE_SIZE = ESPHOME_ESP32_BLE_QUEUE_SIZE;
#if defined(USE_ESP32_VARIANT_ESP32) || defined(USE_PSRAM)
// Queue and pool slot arrays: 32-bit-only IRAM (or DRAM) on the original ESP32, PSRAM on the other variants
static constexpr bool BLE_QUEUE_HEAP_SLOTS = true;
#else
static constexpr bool BLE_QUEUE_HEAP_SLOTS = false;
#endif
#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS
// Pooled events live in the 32-bit-only IRAM heap too, and are only ever copied in and out
using PooledBLEEvent = BLEEventWords;
static constexpr EventPoolStorage BLE_EVENT_POOL_STORAGE = EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY;
#else
using PooledBLEEvent = BLEEvent;
static constexpr EventPoolStorage BLE_EVENT_POOL_STORAGE = BLE_QUEUE_HEAP_SLOTS
                                                               ? EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY_SLOTS
                                                               : EventPoolStorage::EVENT_POOL_STORAGE_INLINE;
#endif
// Handlers can be slower than the stack refills the queue (VERY_VERBOSE UART logs, heavy GATT traffic)
static constexpr uint8_t MAX_EVENTS_PER_LOOP = 32;
// Loop passes that empty a full queue
static constexpr uint8_t FULL_QUEUE_DRAIN_PASSES = (MAX_BLE_QUEUE_SIZE + MAX_EVENTS_PER_LOOP - 1) / MAX_EVENTS_PER_LOOP;

inline uint64_t ble_addr_to_uint64(const esp_bd_addr_t address) {
  uint64_t u = 0;
  u |= uint64_t(address[0] & 0xFF) << 40;
  u |= uint64_t(address[1] & 0xFF) << 32;
  u |= uint64_t(address[2] & 0xFF) << 24;
  u |= uint64_t(address[3] & 0xFF) << 16;
  u |= uint64_t(address[4] & 0xFF) << 8;
  u |= uint64_t(address[5] & 0xFF) << 0;
  return u;
}

// NOLINTNEXTLINE(modernize-use-using)
typedef struct {
  void *peer_device;
  bool connected;
  uint16_t mtu;
} conn_status_t;

enum IoCapability {
  IO_CAP_OUT = ESP_IO_CAP_OUT,
  IO_CAP_IO = ESP_IO_CAP_IO,
  IO_CAP_IN = ESP_IO_CAP_IN,
  IO_CAP_NONE = ESP_IO_CAP_NONE,
  IO_CAP_KBDISP = ESP_IO_CAP_KBDISP,
};

#ifdef ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS
enum AuthReqMode {
  AUTH_REQ_NO_BOND = ESP_LE_AUTH_NO_BOND,
  AUTH_REQ_BOND = ESP_LE_AUTH_BOND,
  AUTH_REQ_MITM = ESP_LE_AUTH_REQ_MITM,
  AUTH_REQ_BOND_MITM = ESP_LE_AUTH_REQ_BOND_MITM,
  AUTH_REQ_SC_ONLY = ESP_LE_AUTH_REQ_SC_ONLY,
  AUTH_REQ_SC_BOND = ESP_LE_AUTH_REQ_SC_BOND,
  AUTH_REQ_SC_MITM = ESP_LE_AUTH_REQ_SC_MITM,
  AUTH_REQ_SC_MITM_BOND = ESP_LE_AUTH_REQ_SC_MITM_BOND,
};
#endif

enum BLEComponentState : uint8_t {
  /** Nothing has been initialized yet. */
  BLE_COMPONENT_STATE_OFF = 0,
  /** BLE should be disabled on next loop. */
  BLE_COMPONENT_STATE_DISABLE,
  /** BLE is disabled. */
  BLE_COMPONENT_STATE_DISABLED,
  /** BLE should be enabled on next loop. */
  BLE_COMPONENT_STATE_ENABLE,
  /** BLE is active. */
  BLE_COMPONENT_STATE_ACTIVE,
};

class ESP32BLE final : public Component {
 public:
  void set_io_capability(IoCapability io_capability) { this->io_cap_ = (esp_ble_io_cap_t) io_capability; }

#ifdef ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS
  void set_max_key_size(uint8_t key_size) { this->max_key_size_ = key_size; }
  void set_min_key_size(uint8_t key_size) { this->min_key_size_ = key_size; }
  void set_auth_req(AuthReqMode req) { this->auth_req_mode_ = (esp_ble_auth_req_t) req; }
#endif

  void set_advertising_cycle_time(uint32_t advertising_cycle_time) {
    this->advertising_cycle_time_ = advertising_cycle_time;
  }
  uint32_t get_advertising_cycle_time() const { return this->advertising_cycle_time_; }
#ifdef USE_ESP32_BLE_ADVERTISING
  void set_advertise_services(bool advertise) { this->advertise_services_ = advertise; }
#endif

  void enable() { this->request_state_(true); }
  void disable() { this->request_state_(false); }
  void set_enabled(bool enabled) { this->request_state_(enabled); }
#ifdef USE_ESP32_BLE_SWITCH
  SUB_SWITCH(enabled)
#endif
  ESPHOME_ALWAYS_INLINE bool is_active() { return this->state_ == BLE_COMPONENT_STATE_ACTIVE; }
  void setup() override;
  void loop() override;
  void dump_config() override;
  /// Adapter MAC in printable (MSB-first) order; all-zero until the stack is up.
  void get_mac_msb_first(uint8_t out[MAC_ADDRESS_SIZE]) const;
  float get_setup_priority() const override;
  void set_name(const char *name) { this->name_ = name; }
  // BLE device names are limited to 20 bytes (UTF-8)
  static constexpr size_t DEVICE_NAME_BUFFER_SIZE = 21;
  /// The device name; written to `buffer` unless the configured name is used as is.
  const char *device_name(char *buffer) const;

#ifdef USE_ESP32_BLE_ADVERTISING
  /** Request advertising on behalf of a component.
   *
   * Requests are reference counted: advertising runs until every component that called
   * advertising_start() has released it again with advertising_stop(). Each component must
   * pair its calls, so nothing advertises until something actually asks for it.
   */
  void advertising_start();
  /// Release a request made with advertising_start(); advertising stops at the last release.
  void advertising_stop();
  /// Apply the current payload and request count: advertise while requested, otherwise stop.
  void advertising_refresh();
  void advertising_set_service_data(const std::vector<uint8_t> &data);
  void advertising_set_manufacturer_data(const std::vector<uint8_t> &data);
  void advertising_set_appearance(uint16_t appearance) { this->appearance_ = appearance; }
  void advertising_set_service_data_and_name(std::span<const uint8_t> data, bool include_name);
  void advertising_add_service_uuid(ESPBTUUID uuid);
  void advertising_remove_service_uuid(ESPBTUUID uuid);
  /// Keep `uuid` and the service data alone in the advertising packet; applies on the next refresh.
  void advertising_set_priority_uuid(ESPBTUUID uuid);
  void advertising_clear_priority_uuid();
  void advertising_register_raw_advertisement_callback(std::function<void(bool)> &&callback);
#endif

#ifdef ESPHOME_ESP32_BLE_GAP_EVENT_HANDLER_COUNT
  template<typename F> void add_gap_event_callback(F &&callback) {
    this->gap_event_callbacks_.add(std::forward<F>(callback));
  }
#endif
#ifdef ESPHOME_ESP32_BLE_GAP_SCAN_EVENT_HANDLER_COUNT
  template<typename F> void add_gap_scan_event_callback(F &&callback) {
    this->gap_scan_event_callbacks_.add(std::forward<F>(callback));
  }
#endif
#if defined(USE_ESP32_BLE_CLIENT) && defined(ESPHOME_ESP32_BLE_GATTC_EVENT_HANDLER_COUNT)
  template<typename F> void add_gattc_event_callback(F &&callback) {
    this->gattc_event_callbacks_.add(std::forward<F>(callback));
  }
#endif
#if defined(USE_ESP32_BLE_SERVER) && defined(ESPHOME_ESP32_BLE_GATTS_EVENT_HANDLER_COUNT)
  template<typename F> void add_gatts_event_callback(F &&callback) {
    this->gatts_event_callbacks_.add(std::forward<F>(callback));
  }
#endif
#ifdef ESPHOME_ESP32_BLE_BLE_STATUS_EVENT_HANDLER_COUNT
  template<typename F> void add_ble_status_event_callback(F &&callback) {
    this->ble_status_event_callbacks_.add(std::forward<F>(callback));
  }
#endif
  void set_enable_on_boot(bool enable_on_boot) { this->enable_on_boot_ = enable_on_boot; }

 protected:
#ifdef USE_ESP32_BLE_SERVER
  static void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);
#endif
#ifdef USE_ESP32_BLE_CLIENT
  static void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param);
#endif
  static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);

  // Handle DISABLE and ENABLE transitions when not in the ACTIVE state.
  // Other non-ACTIVE states (e.g. OFF, DISABLED) are currently treated as no-ops.
  void __attribute__((noinline)) loop_handle_state_transition_not_active_();

  uint8_t *conn_param_failed_slot_(const uint8_t *bda);
  void forget_conn_param_failure_(const uint8_t *bda);

  bool ble_setup_();
  bool ble_dismantle_();
  void request_state_(bool enable);
  // Drop what the old stack queued; the next stack reuses the same interface ids.
  void drain_ble_events_() {
    PooledBLEEvent *ble_event;
    while ((ble_event = this->ble_events_.pop()) != nullptr) {
#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS
      BLEEvent dropped(*ble_event);  // owns and frees the heap data
#endif
      this->ble_event_pool_.release(ble_event);
    }
    this->ble_events_.get_and_reset_dropped_count();
  }
  ESPHOME_ALWAYS_INLINE void advertising_loop_() {
#ifdef USE_ESP32_BLE_ADVERTISING
    this->advertising_deferred_passes_ = 0;
    if (this->advertising_ != nullptr)
      this->advertising_->loop();
#endif
  }
#ifdef USE_ESP32_BLE_ADVERTISING
  void advertising_init_();
  void advertising_cancel_start_() {
    this->advertising_deferred_passes_ = 0;
    if (this->advertising_ != nullptr)
      this->advertising_->cancel_start();
  }
  bool advertising_start_pending_() const {
    return this->advertising_ != nullptr && this->advertising_->is_start_pending();
  }
#endif

  // BLE uses the core wake_loop_threadsafe() mechanism to wake the main event loop
  // from BLE tasks. This enables low-latency (~12μs) event processing instead of
  // waiting for select() timeout (0-16ms). The wake socket is shared with other
  // components that need this functionality.

 private:
  template<typename... Args> friend void enqueue_ble_event(Args... args);
  // Out of line: the atomic add is a compare-and-swap loop on Xtensa, shared by every enqueue path
  static void count_dropped_event() __attribute__((noinline));
  // An advertisement or notification that finds the queue at its bulk limit is dropped and counted
  static bool bulk_event_dropped(size_t queued);

#ifdef ESPHOME_ESP32_BLE_GAP_EVENT_HANDLER_COUNT
  StaticCallbackManager<ESPHOME_ESP32_BLE_GAP_EVENT_HANDLER_COUNT,
                        void(esp_gap_ble_cb_event_t, esp_ble_gap_cb_param_t *)>
      gap_event_callbacks_;
#endif
#ifdef ESPHOME_ESP32_BLE_GAP_SCAN_EVENT_HANDLER_COUNT
  StaticCallbackManager<ESPHOME_ESP32_BLE_GAP_SCAN_EVENT_HANDLER_COUNT, void(const BLEScanResult &)>
      gap_scan_event_callbacks_;
#endif
#if defined(USE_ESP32_BLE_CLIENT) && defined(ESPHOME_ESP32_BLE_GATTC_EVENT_HANDLER_COUNT)
  StaticCallbackManager<ESPHOME_ESP32_BLE_GATTC_EVENT_HANDLER_COUNT,
                        void(esp_gattc_cb_event_t, esp_gatt_if_t, esp_ble_gattc_cb_param_t *)>
      gattc_event_callbacks_;
#endif
#if defined(USE_ESP32_BLE_SERVER) && defined(ESPHOME_ESP32_BLE_GATTS_EVENT_HANDLER_COUNT)
  StaticCallbackManager<ESPHOME_ESP32_BLE_GATTS_EVENT_HANDLER_COUNT,
                        void(esp_gatts_cb_event_t, esp_gatt_if_t, esp_ble_gatts_cb_param_t *)>
      gatts_event_callbacks_;
#endif
#ifdef ESPHOME_ESP32_BLE_BLE_STATUS_EVENT_HANDLER_COUNT
  StaticCallbackManager<ESPHOME_ESP32_BLE_BLE_STATUS_EVENT_HANDLER_COUNT, void()> ble_status_event_callbacks_;
#endif

  // Large objects (size depends on template parameters, but typically aligned to 4 bytes)
  esphome::LockFreeQueue<PooledBLEEvent, MAX_BLE_QUEUE_SIZE, BLE_QUEUE_HEAP_SLOTS> ble_events_;
  // Pool sized to queue capacity (SIZE-1) because LockFreeQueue<T,N> is a ring
  // buffer that holds N-1 elements (one slot distinguishes full from empty).
  // This guarantees allocate() returns nullptr before push() can fail, which:
  //  1. Prevents leaking a pool slot (the Nth allocate succeeds but push fails)
  //  2. Avoids needing release() on the producer path after a failed push(),
  //     preserving the SPSC contract on the pool's internal free list
  // Up to 8 KB of events, in PSRAM when there is some; no interrupt touches them.
  esphome::EventPool<PooledBLEEvent, MAX_BLE_QUEUE_SIZE - 1, BLE_EVENT_POOL_STORAGE, RAMAllocator<PooledBLEEvent>::NONE>
      ble_event_pool_;

  // 4-byte aligned members
#ifdef USE_ESP32_BLE_ADVERTISING
  BLEAdvertising *advertising_{};  // 4 bytes (pointer)
#endif
  const char *name_{nullptr};          // 4 bytes (pointer to string literal in flash)
  uint32_t advertising_cycle_time_{};  // 4 bytes

  // 2-byte aligned members
  uint16_t appearance_{0};  // 2 bytes

  // 1-byte aligned members (grouped together to minimize padding)
  esp_ble_io_cap_t io_cap_{ESP_IO_CAP_NONE};          // 1 byte (uint8_t typedef)
  BLEComponentState state_{BLE_COMPONENT_STATE_OFF};  // 1 byte (uint8_t enum)
  bool enable_on_boot_{};                             // 1 byte
  // Peers already warned about a failed conn param update, one per connection; all-zero is free
  esp_bd_addr_t conn_param_failed_bdas_[USE_ESP32_BLE_MAX_CONNECTIONS]{};
#ifdef USE_ESP32_BLE_ADVERTISING
  uint8_t advertising_ref_count_{0};        // 1 byte, number of components requesting advertising
  uint8_t advertising_deferred_passes_{0};  // 1 byte, budget-cut passes the pending start has waited
  bool advertise_services_{true};           // 1 byte
#endif

#ifdef ESPHOME_ESP32_BLE_EXTENDED_AUTH_PARAMS
  optional<esp_ble_auth_req_t> auth_req_mode_;

  uint8_t max_key_size_{0};  // range is 7..16, 0 is unset
  uint8_t min_key_size_{0};  // range is 7..16, 0 is unset
#endif
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
extern ESP32BLE *global_ble;

}  // namespace esphome::esp32_ble

#endif
