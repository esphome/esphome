#pragma once

#include "ble_service.h"
#include "ble_characteristic.h"

#include "esphome/components/esp32_ble/ble.h"
#include "esphome/components/esp32_ble/ble_uuid.h"
#include "esphome/components/bytebuffer/bytebuffer.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include <memory>
#include <vector>
#include <unordered_map>

#ifdef USE_ESP32

#include <esp_gatts_api.h>

namespace esphome::esp32_ble_server {

using namespace esp32_ble;
using namespace bytebuffer;

class BLEServer final : public Component, public Parented<ESP32BLE> {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override;
  bool can_proceed() override;

  ESPHOME_ALWAYS_INLINE bool is_running() { return this->parent_->is_active() && this->state_ == RUNNING; }

  void set_manufacturer_data(const std::vector<uint8_t> &data) {
    this->manufacturer_data_ = data;
    this->restart_advertising_();
  }

  /** Whether this server needs the device to advertise so clients can find and connect to it.
   *
   * False for a server that only hosts services created at runtime (e.g. improv_ble), which
   * request advertising themselves for as long as they need it.
   */
  void set_advertising_required(bool required) { this->advertising_required_ = required; }

  void set_max_clients(uint8_t max_clients) { this->max_clients_ = max_clients; }
  uint8_t get_max_clients() const { return this->max_clients_; }

  BLEService *create_service(ESPBTUUID uuid, bool advertise = false, uint16_t num_handles = 15);
  void remove_service(ESPBTUUID uuid, uint8_t inst_id = 0);
  BLEService *get_service(ESPBTUUID uuid, uint8_t inst_id = 0);
  void enqueue_start_service(BLEService *service) {
    service->set_should_start(true);
    this->enable_loop();
  }
  void set_device_information_service(BLEService *service) { this->device_information_service_ = service; }

  esp_gatt_if_t get_gatts_if() { return this->gatts_if_; }
  uint32_t get_connected_client_count() { return this->client_count_; }
  const uint16_t *get_clients() const { return this->clients_; }
  uint8_t get_client_count() const { return this->client_count_; }
#ifdef USE_ESP32_BLE_SERVER_CLIENT_MTU
  /// ATT MTU negotiated with the client on `conn_id`, or the default 23 if the client is unknown or has not negotiated.
  /// Always 23 inside on_connect (the exchange comes later) and on_disconnect (the client is already removed).
  /// Only tracks exchanges started by the client; if this device started the exchange as a ble_client, the value is
  /// not updated. Needs esp32_ble_server.request_client_mtu() in codegen.
  uint16_t get_client_mtu(uint16_t conn_id) const;
#endif

  void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);

  void ble_before_disabled_event_handler();

#ifdef USE_ESP32_BLE_SERVER_SECURITY
  void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);

  void set_pairing_enabled(bool pairing_enabled) { this->pairing_enabled_ = pairing_enabled; }
#ifdef USE_ESP32_BLE_SERVER_STATIC_PASSKEY
  void set_passkey(uint32_t passkey) { this->passkey_ = passkey; }
#endif
  /// Answer a passkey request from the connected client at `address`.
  void passkey_reply(uint64_t address, uint32_t passkey);
  /// Accept or reject a numeric comparison request from the connected client at `address`.
  void numeric_comparison_reply(uint64_t address, bool accept);
#endif
  void remove_bond(uint64_t address);

  // Direct callback registration - supports multiple callbacks
  template<typename F> void on_connect(F &&callback) {
    this->callbacks_.push_back({CallbackType::ON_CONNECT, Callback<void(uint16_t)>::create(std::forward<F>(callback))});
  }
  template<typename F> void on_disconnect(F &&callback) {
    this->callbacks_.push_back(
        {CallbackType::ON_DISCONNECT, Callback<void(uint16_t)>::create(std::forward<F>(callback))});
  }
#ifdef USE_ESP32_BLE_SERVER_ON_PASSKEY_REQUEST
  template<typename F> void add_on_passkey_request_callback(F &&callback) {
    this->passkey_request_callback_.add(std::forward<F>(callback));
  }
#endif
#ifdef USE_ESP32_BLE_SERVER_ON_PASSKEY_NOTIFICATION
  template<typename F> void add_on_passkey_notification_callback(F &&callback) {
    this->passkey_notification_callback_.add(std::forward<F>(callback));
  }
#endif
#ifdef USE_ESP32_BLE_SERVER_ON_NUMERIC_COMPARISON_REQUEST
  template<typename F> void add_on_numeric_comparison_request_callback(F &&callback) {
    this->numeric_comparison_request_callback_.add(std::forward<F>(callback));
  }
#endif

 protected:
  enum class CallbackType : uint8_t {
    ON_CONNECT,
    ON_DISCONNECT,
  };

  struct CallbackEntry {
    CallbackType type;
    Callback<void(uint16_t)> callback;
  };

  void restart_advertising_();
  void request_advertising_();
  void release_advertising_();

  int8_t find_client_index_(uint16_t conn_id) const;
  void add_client_(const esp_ble_gatts_cb_param_t::gatts_connect_evt_param &connect);
#ifdef USE_ESP32_BLE_SERVER_SECURITY
  bool is_client_address_(const esp_bd_addr_t address) const;
#endif
  void remove_client_(uint16_t conn_id);
  void dispatch_callbacks_(CallbackType type, uint16_t conn_id);

  std::vector<CallbackEntry> callbacks_;
#ifdef USE_ESP32_BLE_SERVER_ON_PASSKEY_REQUEST
  CallbackManager<void(uint64_t)> passkey_request_callback_;
#endif
#ifdef USE_ESP32_BLE_SERVER_ON_PASSKEY_NOTIFICATION
  CallbackManager<void(uint64_t, uint32_t)> passkey_notification_callback_;
#endif
#ifdef USE_ESP32_BLE_SERVER_ON_NUMERIC_COMPARISON_REQUEST
  CallbackManager<void(uint64_t, uint32_t)> numeric_comparison_request_callback_;
#endif

#ifdef USE_ESP32_BLE_SERVER_STATIC_PASSKEY
  uint32_t passkey_{0};
#endif
  std::vector<uint8_t> manufacturer_data_{};
  esp_gatt_if_t gatts_if_{0};
  bool registered_{false};
#ifdef USE_ESP32_BLE_SERVER_SECURITY
  bool pairing_enabled_{true};
#endif
  bool advertising_required_{true};
  bool advertising_requested_{false};

  uint16_t clients_[USE_ESP32_BLE_MAX_CONNECTIONS]{};
#ifdef USE_ESP32_BLE_SERVER_CLIENT_MTU
  // ATT MTU of each entry in clients_, kept in the same order
  uint16_t client_mtus_[USE_ESP32_BLE_MAX_CONNECTIONS]{};
#endif
#ifdef USE_ESP32_BLE_SERVER_SECURITY
  // Peer address of each entry in clients_, kept in the same order
  esp_bd_addr_t client_addresses_[USE_ESP32_BLE_MAX_CONNECTIONS]{};
#endif
  uint8_t client_count_{0};
  uint8_t max_clients_{1};
  std::vector<BLEService *> services_{};
  BLEService *device_information_service_{};

  enum State : uint8_t {
    INIT = 0x00,
    REGISTERING,
    STARTING_SERVICE,
    RUNNING,
  } state_{INIT};
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
extern BLEServer *global_ble_server;

}  // namespace esphome::esp32_ble_server

#endif
