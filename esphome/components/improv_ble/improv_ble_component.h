#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#include "esphome/components/improv_base/improv_base.h"
#include "esphome/components/wifi/wifi_component.h"

#ifdef USE_IMPROV_BLE_STATE_CALLBACK
#include "esphome/core/automation.h"
#endif

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#ifdef USE_OUTPUT
#include "esphome/components/output/binary_output.h"
#endif

#include <span>
#include <vector>

// ESP-IDF is currently the only target platform with a BLE GATT server, so it is
// the only backend this component has. The Python side keeps the platform table
// (BLE_SERVER_BACKENDS in __init__.py); a second backend adds another arm here.
#ifdef USE_ESP32

#include "esphome/components/esp32_ble_server/ble_characteristic.h"
#include "esphome/components/esp32_ble_server/ble_server.h"

#include <improv.h>

#include "wifi_network_list.h"

namespace esphome::improv_ble {

using namespace esp32_ble_server;

class ImprovBLEComponent final : public Component, public improv_base::ImprovBase {
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(authorizer)
#endif

 public:
  ImprovBLEComponent();
  void dump_config() override;
  void loop() override;
  void setup() override;
  void setup_characteristics();

  float get_setup_priority() const override;
  void start();
  void stop();
  bool is_active() const { return this->state_ != improv::STATE_STOPPED; }
  bool should_start() const { return this->should_start_; }

#ifdef USE_IMPROV_BLE_STATE_CALLBACK
  template<typename F> void add_on_state_callback(F &&callback) {
    this->state_callback_.add(std::forward<F>(callback));
  }
#endif
#ifdef USE_OUTPUT
  void set_status_indicator(output::BinaryOutput *status_indicator) { this->status_indicator_ = status_indicator; }
#endif
  void set_identify_duration(uint32_t identify_duration) { this->identify_duration_ = identify_duration; }
  void set_authorized_duration(uint32_t authorized_duration) { this->authorized_duration_ = authorized_duration; }

  void set_wifi_timeout(uint32_t wifi_timeout) { this->wifi_timeout_ = wifi_timeout; }
  uint32_t get_wifi_timeout() const { return this->wifi_timeout_; }

  improv::State get_improv_state() const { return this->state_; }
  improv::Error get_improv_error_state() const { return this->error_state_; }

 protected:
  uint32_t identify_start_{0};
  uint32_t identify_duration_;
  uint32_t authorized_start_{0};
  uint32_t authorized_duration_;

  uint32_t wifi_timeout_{};

  WiFiListRequest wifi_list_request_;

  std::vector<uint8_t> incoming_data_;
  wifi::WiFiAP connecting_sta_;
  // Single byte fields here fill the alignment gap between connecting_sta_ and the next pointer
  uint8_t incoming_conn_id_{0};  // Client that sent incoming_data_; ids are small link indexes
  improv::State state_{improv::STATE_STOPPED};
  improv::Error error_state_{improv::ERROR_NONE};
  bool should_start_{false};
  bool status_indicator_state_{false};
  bool advertising_device_name_{false};
  bool advertising_requested_{false};

  BLEService *service_{nullptr};
  BLECharacteristic *status_{nullptr};
  BLECharacteristic *error_{nullptr};
  BLECharacteristic *rpc_response_{nullptr};

#ifdef USE_OUTPUT
  output::BinaryOutput *status_indicator_{nullptr};
#endif

#ifdef USE_IMPROV_BLE_STATE_CALLBACK
  CallbackManager<void(improv::State, improv::Error)> state_callback_{};
#endif

  uint32_t last_name_adv_time_{0};
  void set_status_indicator_state_(bool state);
  void update_advertising_type_();
  void request_advertising_();
  void release_advertising_();

  void set_state_(improv::State state, bool update_advertising = true);
  void set_error_(improv::Error error);
  // Frees a left-over service once the stack has created it, then idles the loop
  void finish_stop_();
  void remove_service_();
  improv::State get_initial_state_() const;
  void send_response_(std::span<const uint8_t> response);
  void process_incoming_data_();
  void on_wifi_connect_timeout_();
  void check_wifi_connection_();
  void save_connecting_sta_();
  bool check_identify_();
  void advertise_service_data_();
  uint8_t get_capabilities_() const;

  bool can_scan_wifi_() const;
  bool has_wifi_results_() const;
  void prescan_wifi_();
  void watch_wifi_scan_();
  void start_wifi_scan_();
  void request_wifi_list_();
  void on_wifi_scan_results_(const wifi::wifi_scan_vector_t<wifi::WiFiScanResult> &results);
  void send_wifi_list_();
  void send_empty_wifi_list_();
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
extern ImprovBLEComponent *global_improv_component;

}  // namespace esphome::improv_ble

#endif
