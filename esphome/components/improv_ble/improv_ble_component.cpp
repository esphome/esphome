#include "improv_ble_component.h"

#include <algorithm>
#include <array>
#include <span>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#ifdef USE_PROVISIONING
#include "esphome/components/provisioning/provisioning.h"
#endif

#ifdef USE_ESP32

#include "esphome/components/bytebuffer/bytebuffer.h"
#include "esphome/components/esp32_ble/ble.h"
#include "esphome/components/esp32_ble_server/ble_2902.h"

namespace esphome::improv_ble {

using namespace bytebuffer;

ESPHOME_LOG_TAG(TAG, "improv_ble.component");

static constexpr uint32_t STOP_SERVICE_TIMEOUT_ID = 0;
static constexpr uint32_t WIFI_CONNECT_TIMEOUT_ID = 1;
static constexpr uint32_t WIFI_SCAN_TIMEOUT_ID = 2;

// Improv BLE capability bit; the Improv library only defines the one for identify
static constexpr uint8_t CAPABILITY_GET_WIFI_NETWORKS = 0x04;
// A scan sharing the radio with BLE takes ~9 s on ESP32-S3, so keep comfortable headroom.
static constexpr uint32_t WIFI_SCAN_TIMEOUT_MS = 15000;

static constexpr size_t IMPROV_MAX_LOG_BYTES = 128;
static constexpr char ESPHOME_MY_LINK[] = "https://my.home-assistant.io/redirect/config_flow_start?domain=esphome";
// Reserves the ESPHOME_MY_LINK entry; a maximal next URL displaces only the
// lower value web server URL
static constexpr size_t MAX_NEXT_URL_LEN =
    improv::RPC_RESPONSE_MAX_SIZE - improv_base::RPC_RESPONSE_OVERHEAD - 1 - sizeof(ESPHOME_MY_LINK);
static constexpr uint16_t STOP_ADVERTISING_DELAY =
    10000;  // Delay (ms) before stopping service to allow BLE clients to read the final state
static constexpr uint16_t NAME_ADVERTISING_INTERVAL = 60000;  // Advertise name every 60 seconds
static constexpr uint16_t NAME_ADVERTISING_DURATION = 1000;   // Advertise name for 1 second

// Improv service data constants
static constexpr uint8_t IMPROV_SERVICE_DATA_SIZE = 8;
static constexpr uint8_t IMPROV_PROTOCOL_ID_1 = 0x77;  // 'P' << 1 | 'R' >> 7
static constexpr uint8_t IMPROV_PROTOCOL_ID_2 = 0x46;  // 'I' << 1 | 'M' >> 7

ImprovBLEComponent::ImprovBLEComponent() { global_improv_component = this; }

static bool provisioning_closed() {
#ifdef USE_PROVISIONING
  return provisioning::global_provisioning_manager != nullptr && provisioning::global_provisioning_manager->closed();
#else
  return false;
#endif
}

void ImprovBLEComponent::setup() {
#ifdef USE_BINARY_SENSOR
  if (this->authorizer_binary_sensor_ != nullptr) {
    this->authorizer_binary_sensor_->add_on_state_callback([this](bool state) {
      if (state) {
        this->authorized_start_ = millis();
        this->identify_start_ = 0;
      }
    });
  }
#endif
  global_ble_server->on_connect([this](uint16_t conn_id) { this->prescan_wifi_(); });
  global_ble_server->on_disconnect([this](uint16_t conn_id) {
    // A new client often reuses the id, so drop the unfinished command.
    // Other links end here too, so check the id.
    if (conn_id == this->incoming_conn_id_)
      this->incoming_data_.clear();
    this->set_error_(improv::ERROR_NONE);
    if (global_ble_server->get_client_count() == 0)
      this->wifi_list_request_.cancel_reply();
  });
  wifi::global_wifi_component->add_scan_results_callback(bind_method<&ImprovBLEComponent::on_wifi_scan_results_>(this));

#ifdef USE_PROVISIONING
  if (provisioning::global_provisioning_manager != nullptr) {
    provisioning::global_provisioning_manager->add_on_closed_callback([this]() {
      ESP_LOGD(TAG, "Provisioning window closed; stopping Improv");
      this->stop();
    });
  }
#endif

  // Start with loop disabled - will be enabled by start() when needed
  this->disable_loop();
}

void ImprovBLEComponent::setup_characteristics() {
  this->status_ = this->service_->create_characteristic(
      improv::STATUS_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
  BLEDescriptor *status_descriptor = new BLE2902();
  this->status_->add_descriptor(status_descriptor);

  this->error_ = this->service_->create_characteristic(
      improv::ERROR_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
  BLEDescriptor *error_descriptor = new BLE2902();
  this->error_->add_descriptor(error_descriptor);

  auto *rpc = this->service_->create_characteristic(improv::RPC_COMMAND_UUID, BLECharacteristic::PROPERTY_WRITE);
  rpc->on_write([this](std::span<const uint8_t> data, uint16_t conn_id) {
    if (!data.empty()) {
      // Never join parts sent by different clients
      if (conn_id != this->incoming_conn_id_) {
        this->incoming_data_.clear();
        this->incoming_conn_id_ = conn_id;
      }
      this->incoming_data_.insert(this->incoming_data_.end(), data.begin(), data.end());
    }
  });

  this->rpc_response_ = this->service_->create_characteristic(
      improv::RPC_RESULT_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
  BLEDescriptor *rpc_response_descriptor = new BLE2902();
  this->rpc_response_->add_descriptor(rpc_response_descriptor);

  auto *capabilities_chr =
      this->service_->create_characteristic(improv::CAPABILITIES_UUID, BLECharacteristic::PROPERTY_READ);
  capabilities_chr->set_value(ByteBuffer::wrap(this->get_capabilities_()));
}

uint8_t ImprovBLEComponent::get_capabilities_() const {
  uint8_t capabilities = CAPABILITY_GET_WIFI_NETWORKS;
#ifdef USE_OUTPUT
  if (this->status_indicator_ != nullptr)
    capabilities |= improv::CAPABILITY_IDENTIFY;
#endif
  return capabilities;
}

void ImprovBLEComponent::loop() {
  // A Wi-Fi attempt outlives the BLE session that started it
  this->save_connecting_sta_();
  if (!global_ble_server->is_running()) {
    if (this->state_ != improv::STATE_STOPPED) {
      this->cancel_timeout(STOP_SERVICE_TIMEOUT_ID);
      // Offered again after ble.enable, like the service the server restarts, unless stop() cleared its flag
      this->should_start_ = this->service_->should_start();
      this->state_ = improv::STATE_STOPPED;
      // Turned off here: the STOPPED branch below is skipped while BLE is off
      this->set_status_indicator_state_(false);
#ifdef USE_IMPROV_BLE_STATE_CALLBACK
      this->state_callback_.call(this->state_, this->error_state_);
#endif
      this->release_advertising_();
    }
    if (!this->should_start_)
      this->finish_stop_();
    // Also drops a partial command left from a session that stop() ended
    this->incoming_data_.clear();
    // No disconnect is reported for the clients that disabling BLE drops
    this->wifi_list_request_.cancel_reply();
    return;
  }
  if (this->service_ == nullptr && this->should_start_) {
    // Setup the service
    ESP_LOGD(TAG, "Creating Improv service");
    this->service_ = global_ble_server->create_service(ESPBTUUID::from_raw(improv::SERVICE_UUID), true);
    this->setup_characteristics();
  }

  if (!this->incoming_data_.empty())
    this->process_incoming_data_();
  uint32_t now = App.get_loop_component_start_time();

  // Check if we need to update advertising type
  if (this->state_ != improv::STATE_STOPPED && this->state_ != improv::STATE_PROVISIONED) {
    this->update_advertising_type_();
  }

  switch (this->state_) {
    case improv::STATE_STOPPED:
      this->set_status_indicator_state_(false);

      if (this->should_start_) {
        // A service that an earlier session stopped stays STOPPED and can be started again
        if (this->service_->is_created() || this->service_->is_stopped()) {
          this->service_->start();
        } else if (this->service_->is_running()) {
          // A stop() that landed while the service was starting cleared this; ble.enable must offer it again
          this->service_->set_should_start(true);
          // Start by advertising the device name first BEFORE setting any state
          ESP_LOGV(TAG, "Starting with device name advertising");
          this->advertising_device_name_ = true;
          this->last_name_adv_time_ = App.get_loop_component_start_time();
          // Set the payload before requesting, so advertising starts exactly once
          esp32_ble::global_ble->advertising_set_service_data_and_name(std::span<const uint8_t>{}, true);
          this->request_advertising_();

          // Set initial state based on whether we have an authorizer
          this->set_state_(this->get_initial_state_(), false);
          this->set_error_(improv::ERROR_NONE);
          this->should_start_ = false;  // Clear flag after starting
          // wifi scans once for the list in its retry cycle
          wifi::global_wifi_component->request_provisioning_scan();
          ESP_LOGD(TAG, "Service started!");
        }
      } else {
        this->finish_stop_();
      }
      break;
    case improv::STATE_AWAITING_AUTHORIZATION: {
#ifdef USE_BINARY_SENSOR
      if (this->authorizer_binary_sensor_ == nullptr ||
          (this->authorized_start_ != 0 && ((now - this->authorized_start_) < this->authorized_duration_))) {
        this->set_state_(improv::STATE_AUTHORIZED);
      } else {
        if (!this->check_identify_())
          this->set_status_indicator_state_(true);
      }
#else
      this->set_state_(improv::STATE_AUTHORIZED);
#endif
      this->check_wifi_connection_();
      break;
    }
    case improv::STATE_AUTHORIZED: {
#ifdef USE_BINARY_SENSOR
      if (this->authorizer_binary_sensor_ != nullptr && now - this->authorized_start_ > this->authorized_duration_) {
        ESP_LOGD(TAG, "Authorization timeout");
        this->set_state_(improv::STATE_AWAITING_AUTHORIZATION);
        return;
      }
#endif
      if (!this->check_identify_()) {
        this->set_status_indicator_state_((now % 1000) < 500);
      }
      this->check_wifi_connection_();
      break;
    }
    case improv::STATE_PROVISIONING: {
      this->set_status_indicator_state_((now % 200) < 100);
      this->check_wifi_connection_();
      break;
    }
    case improv::STATE_PROVISIONED: {
      this->incoming_data_.clear();
      this->set_status_indicator_state_(false);
      // Provisioning complete, no further loop execution needed
      this->disable_loop();
      break;
    }
  }
}

void ImprovBLEComponent::set_status_indicator_state_(bool state) {
#ifdef USE_OUTPUT
  if (this->status_indicator_ == nullptr)
    return;
  if (this->status_indicator_state_ == state)
    return;
  this->status_indicator_state_ = state;
  this->status_indicator_->set_state(state);
#endif
}

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
// Indexed by improv::State
PROGMEM_STRING_TABLE(StateStrings, "STOPPED", "AWAITING_AUTHORIZATION", "AUTHORIZED", "PROVISIONING", "PROVISIONED",
                     "UNKNOWN");
#endif

bool ImprovBLEComponent::check_identify_() {
  uint32_t now = millis();

  bool identify = this->identify_start_ != 0 && now - this->identify_start_ <= this->identify_duration_;

  if (identify) {
    uint32_t time = now % 1000;
    this->set_status_indicator_state_(time < 600 && time % 200 < 100);
  }
  return identify;
}

void ImprovBLEComponent::set_state_(improv::State state, bool update_advertising) {
  // Skip if state hasn't changed
  if (this->state_ == state) {
    return;
  }

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  ESP_LOGD(TAG, "State transition: %s (0x%02X) -> %s (0x%02X)", LOG_STR_ARG(StateStrings::get_log_str(this->state_)),
           this->state_, LOG_STR_ARG(StateStrings::get_log_str(state)), state);
#endif
  this->state_ = state;
  if (this->status_ != nullptr && (this->status_->get_value().empty() || this->status_->get_value()[0] != state)) {
    this->status_->set_value(ByteBuffer::wrap(static_cast<uint8_t>(state)));
    if (state != improv::STATE_STOPPED)
      this->status_->notify();
  }
  // Only advertise valid Improv states (0x01-0x04).
  // STATE_STOPPED (0x00) is internal only and not part of the Improv spec.
  // Advertising 0x00 causes undefined behavior in some clients and makes them
  // repeatedly connect trying to determine the actual state.
  if (state != improv::STATE_STOPPED && update_advertising) {
    // State change always overrides name advertising and resets the timer
    this->advertising_device_name_ = false;
    // Reset the timer so we wait another 60 seconds before advertising name
    this->last_name_adv_time_ = App.get_loop_component_start_time();
    // Advertise the new state via service data
    this->advertise_service_data_();
  }
#ifdef USE_IMPROV_BLE_STATE_CALLBACK
  this->state_callback_.call(this->state_, this->error_state_);
#endif
}

void ImprovBLEComponent::set_error_(improv::Error error) {
  if (error != improv::ERROR_NONE) {
    ESP_LOGE(TAG, "Error: %d", error);
  }
  // Null before the service is created and after stop() removes it; disconnects still arrive
  if (this->error_ != nullptr && (this->error_->get_value().empty() || this->error_->get_value()[0] != error)) {
    this->error_->set_value(ByteBuffer::wrap(static_cast<uint8_t>(error)));
    if (this->state_ != improv::STATE_STOPPED)
      this->error_->notify();
  }
}

void ImprovBLEComponent::send_response_(std::span<const uint8_t> response) {
  // Copies into the characteristic's own buffer, which is reused across replies
  this->rpc_response_->set_value(response.data(), response.size());
  if (this->state_ != improv::STATE_STOPPED)
    this->rpc_response_->notify();
}

void ImprovBLEComponent::start() {
  if (this->should_start_ || this->state_ != improv::STATE_STOPPED)
    return;

  // Don't (re)start advertising once the provisioning window has closed - e.g. when
  // wifi tries to restart Improv after the window expired at runtime.
  if (provisioning_closed()) {
    ESP_LOGD(TAG, "Provisioning window closed; not starting Improv");
    return;
  }

  ESP_LOGD(TAG, "Setting Improv to start");
  this->should_start_ = true;
  this->enable_loop();
}

void ImprovBLEComponent::stop() {
  this->should_start_ = false;
  // Also keeps the server from starting the service again after ble.enable
  if (this->service_ != nullptr)
    this->service_->set_should_start(false);
  if (this->state_ == improv::STATE_STOPPED) {
    // loop() removes a service that is left over
    this->enable_loop();
    return;
  }
  // Wait before stopping the service to ensure all BLE clients see the state change.
  // This prevents clients from repeatedly reconnecting and wasting resources by allowing
  // them to observe that the device is provisioned before the service disappears.
  this->set_timeout(STOP_SERVICE_TIMEOUT_ID, STOP_ADVERTISING_DELAY, [this] {
    // Release first so removing the service UUID does not restart advertising on the way out
    this->release_advertising_();
    // Stopped first, so a stop() from a state callback or log listener sees no active state without a service
    this->set_state_(improv::STATE_STOPPED);
    // loop() frees it through finish_stop_(), which waits if ble.enable is re-creating it
    this->enable_loop();
  });
}

void ImprovBLEComponent::finish_stop_() {
  if (this->service_ != nullptr) {
    // Not while the stack is creating it, also during ble.enable: it has no handle to delete yet
    if (!this->service_->is_creating())
      this->remove_service_();
  } else if (this->connecting_sta_.get_ssid().empty()) {
    // Idle until start(); a pending Wi-Fi attempt still needs saving first
    this->disable_loop();
  }
}

void ImprovBLEComponent::remove_service_() {
  if (this->service_ == nullptr)
    return;
  this->wifi_list_request_.cancel_reply();
  // Frees the characteristics and descriptors too; the next start() creates them again
  global_ble_server->remove_service(this->service_->get_uuid(), this->service_->get_inst_id());
  this->service_ = nullptr;
  this->status_ = nullptr;
  this->error_ = nullptr;
  this->rpc_response_ = nullptr;
}

float ImprovBLEComponent::get_setup_priority() const { return setup_priority::AFTER_BLUETOOTH; }

void ImprovBLEComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Improv BLE:");
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Authorizer", this->authorizer_binary_sensor_);
#endif
#ifdef USE_OUTPUT
  ESP_LOGCONFIG(TAG, "  Status Indicator: '%s'", YESNO(this->status_indicator_ != nullptr));
#endif
}

void ImprovBLEComponent::process_incoming_data_() {
  if (this->incoming_data_.size() < 3)
    return;
  uint8_t length = this->incoming_data_[1];

  ESP_LOGV_HEX(TAG, this->incoming_data_.data(), this->incoming_data_.size(), IMPROV_MAX_LOG_BYTES,
               "Processing bytes - %s");
  if (this->incoming_data_.size() - 3 == length) {
    this->set_error_(improv::ERROR_NONE);
    improv::ImprovCommand command = improv::parse_improv_data(this->incoming_data_);
    switch (command.command) {
      case improv::BAD_CHECKSUM:
        ESP_LOGW(TAG, "Error decoding Improv payload");
        this->set_error_(improv::ERROR_INVALID_RPC);
        this->incoming_data_.clear();
        break;
      case improv::WIFI_SETTINGS: {
        // The client has picked a network, and a late list would look like the answer to this command
        this->wifi_list_request_.cancel_reply();
        if (this->state_ != improv::STATE_AUTHORIZED) {
          ESP_LOGW(TAG, "Settings received, but not authorized");
          this->set_error_(improv::ERROR_NOT_AUTHORIZED);
          this->incoming_data_.clear();
          return;
        }
        if (provisioning_closed()) {
          ESP_LOGW(TAG, "Provisioning window closed; refusing settings");
          this->set_error_(improv::ERROR_NOT_AUTHORIZED);
          this->incoming_data_.clear();
          return;
        }
        if (wifi::global_wifi_component->is_disabled()) {
          // Wi-Fi is disabled, so we can't provision. Respond immediately
          // instead of letting the client wait out its provisioning timeout.
          ESP_LOGW(TAG, "Wi-Fi is disabled; cannot provision");
          this->set_error_(improv::ERROR_UNABLE_TO_CONNECT);
          this->incoming_data_.clear();
          return;
        }
        wifi::WiFiAP sta{};
        sta.set_ssid(command.ssid.c_str());
        sta.set_password(command.password.c_str());
        this->connecting_sta_ = sta;

        wifi::global_wifi_component->set_sta(sta);
        wifi::global_wifi_component->start_connecting(sta);
        this->set_state_(improv::STATE_PROVISIONING);
        ESP_LOGD(TAG, "Received Improv Wi-Fi settings ssid=%s, password=" LOG_SECRET("%s"), command.ssid.c_str(),
                 command.password.c_str());

        this->set_timeout(WIFI_CONNECT_TIMEOUT_ID, 30000, [this]() { this->on_wifi_connect_timeout_(); });
        this->incoming_data_.clear();
        break;
      }
      case improv::IDENTIFY:
        this->incoming_data_.clear();
        this->identify_start_ = millis();
        break;
      case improv::GET_WIFI_NETWORKS:
        // Answered without authorization, like IDENTIFY; the Improv BLE specification does not ask for it
        this->incoming_data_.clear();
        this->request_wifi_list_();
        break;
      default:
        ESP_LOGW(TAG, "Unknown Improv payload");
        this->set_error_(improv::ERROR_UNKNOWN_RPC);
        this->incoming_data_.clear();
    }
  } else if (this->incoming_data_.size() - 2 > length) {
    ESP_LOGV(TAG, "Too much data received or data malformed; resetting buffer");
    this->incoming_data_.clear();
  } else {
    ESP_LOGV(TAG, "Waiting for split data packets");
  }
}

bool ImprovBLEComponent::can_scan_wifi_() const {
  // With a network stored, wifi is busy connecting to it and a scan started here would stall that
  return (this->state_ == improv::STATE_AWAITING_AUTHORIZATION || this->state_ == improv::STATE_AUTHORIZED) &&
         !wifi::global_wifi_component->has_sta() && !wifi::global_wifi_component->is_disabled();
}

bool ImprovBLEComponent::has_wifi_results_() const { return !wifi::global_wifi_component->get_scan_result().empty(); }

void ImprovBLEComponent::prescan_wifi_() {
  const WiFiListAction action =
      this->wifi_list_request_.on_prescan(App.get_loop_component_start_time(), this->has_wifi_results_(),
                                          this->can_scan_wifi_(), wifi::global_wifi_component->is_scanning());
  if (action == WiFiListAction::WIFI_LIST_ACTION_START_SCAN) {
    this->start_wifi_scan_();
  } else if (action == WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN) {
    this->watch_wifi_scan_();
  }
}

void ImprovBLEComponent::start_wifi_scan_() {
  this->watch_wifi_scan_();
  wifi::global_wifi_component->start_scanning();
}

void ImprovBLEComponent::watch_wifi_scan_() {
  this->wifi_list_request_.on_scan_started();
  this->set_timeout(WIFI_SCAN_TIMEOUT_ID, WIFI_SCAN_TIMEOUT_MS, [this]() {
    ESP_LOGW(TAG, "Wi-Fi scan found nothing or did not run");
    if (this->wifi_list_request_.on_timeout())
      this->send_empty_wifi_list_();
  });
}

void ImprovBLEComponent::request_wifi_list_() {
  switch (this->wifi_list_request_.on_request(App.get_loop_component_start_time(), this->has_wifi_results_(),
                                              this->can_scan_wifi_(), wifi::global_wifi_component->is_scanning())) {
    case WiFiListAction::WIFI_LIST_ACTION_SEND_RESULTS:
      this->send_wifi_list_();
      break;
    case WiFiListAction::WIFI_LIST_ACTION_SEND_EMPTY:
      ESP_LOGD(TAG, "No recent Wi-Fi scan to list");
      this->send_empty_wifi_list_();
      break;
    case WiFiListAction::WIFI_LIST_ACTION_START_SCAN:
      this->start_wifi_scan_();
      break;
    case WiFiListAction::WIFI_LIST_ACTION_WATCH_SCAN:
      this->watch_wifi_scan_();
      break;
    case WiFiListAction::WIFI_LIST_ACTION_WAIT:
      break;
  }
}

void ImprovBLEComponent::on_wifi_scan_results_(const wifi::wifi_scan_vector_t<wifi::WiFiScanResult> &results) {
  // wifi keeps only the configured networks from a scan made while Improv is not active, and a scan started before
  // Improv may be limited to the stored network
  const bool complete = this->is_active() && !wifi::global_wifi_component->is_scan_filtered();
  const bool was_watching = this->wifi_list_request_.is_scanning();
  if (this->wifi_list_request_.on_results(App.get_loop_component_start_time(), complete))
    this->send_wifi_list_();
  // A client still waits for the full scan wifi starts next; it gets its own timeout
  if (this->wifi_list_request_.is_scanning()) {
    this->watch_wifi_scan_();
  } else if (was_watching) {
    this->cancel_timeout(WIFI_SCAN_TIMEOUT_ID);
  }
}

void ImprovBLEComponent::send_wifi_list_() {
  // Only RPC Result subscribers receive the notification; check them when the reply is ready.
  // Without one the list is only read back, which long reads serve whole at any MTU
  uint16_t mtu = UINT16_MAX;
  for (uint16_t conn_id : std::span(global_ble_server->get_clients(), global_ble_server->get_client_count())) {
    if (this->rpc_response_->is_subscribed(conn_id))
      mtu = std::min(mtu, global_ble_server->get_client_mtu(conn_id));
  }

  std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
  const auto list = build_wifi_network_list(wifi::global_wifi_component->get_scan_result(), mtu, buf);
  ESP_LOGD(TAG, "Sending %u of %u Wi-Fi networks (MTU %u)", list.sent, list.found, mtu);
  this->send_response_(list.response);
}

void ImprovBLEComponent::send_empty_wifi_list_() {
  // Command, no data, and the checksum: the sum of the bytes before it
  static constexpr uint8_t EMPTY_WIFI_LIST[] = {improv::GET_WIFI_NETWORKS, 0x00, improv::GET_WIFI_NETWORKS};
  this->send_response_(EMPTY_WIFI_LIST);
}

void ImprovBLEComponent::on_wifi_connect_timeout_() {
  // Once BLE ended the session, Wi-Fi keeps trying these credentials, so they stay pending until it connects
  if (this->state_ != improv::STATE_PROVISIONING)
    return;
  this->connecting_sta_ = {};
  this->set_error_(improv::ERROR_UNABLE_TO_CONNECT);
  this->set_state_(improv::STATE_AUTHORIZED);
#ifdef USE_BINARY_SENSOR
  if (this->authorizer_binary_sensor_ != nullptr)
    this->authorized_start_ = millis();
#endif
  ESP_LOGW(TAG, "Timed out while connecting to Wi-Fi network");
  wifi::global_wifi_component->clear_sta();
}

void ImprovBLEComponent::check_wifi_connection_() {
  // Also waits for save_connecting_sta_(), which skips a pass while the joined SSID still reads empty
  if (!wifi::global_wifi_component->is_connected() || !this->connecting_sta_.get_ssid().empty()) {
    return;
  }

  if (this->state_ == improv::STATE_PROVISIONING) {
    this->cancel_timeout(WIFI_CONNECT_TIMEOUT_ID);

    // Build the URL list directly into a stack buffer with no heap allocation
    std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
    improv::RpcResponseBuilder builder(buf, improv::WIFI_SETTINGS);

#ifdef USE_IMPROV_NEXT_URL
    // Add next_url if configured (should be first per Improv BLE spec)
    this->add_next_url_(builder, MAX_NEXT_URL_LEN);
#endif

    // Add default URLs for backward compatibility; MAX_NEXT_URL_LEN reserves this
    // entry's space, so it always fits
    builder.add_string(ESPHOME_MY_LINK, sizeof(ESPHOME_MY_LINK) - 1);
#ifdef USE_WEBSERVER
    for (auto &ip : wifi::global_wifi_component->wifi_sta_ip_addresses()) {
      if (ip.is_ip4()) {
        this->add_webserver_url_(builder, ip);
        break;
      }
    }
#endif
    this->send_response_(builder.finish());
  } else if (this->is_active() && this->state_ != improv::STATE_PROVISIONED) {
    ESP_LOGD(TAG, "WiFi provisioned externally");
  }

  this->set_state_(improv::STATE_PROVISIONED);
  this->stop();
}

void ImprovBLEComponent::save_connecting_sta_() {
  if (this->connecting_sta_.get_ssid().empty() || !wifi::global_wifi_component->is_connected())
    return;
  std::array<char, wifi::SSID_BUFFER_SIZE> ssid;
  const char *joined = wifi::global_wifi_component->wifi_ssid_to(ssid);
  // Empty while a disconnect is still on its way; check again on the next pass
  if (joined[0] == '\0')
    return;
  // Only for the network Improv asked for: the captive portal may have set another one since
  if (this->connecting_sta_.get_ssid() == joined)
    wifi::global_wifi_component->save_wifi_sta(this->connecting_sta_.get_ssid(), this->connecting_sta_.get_password());
  this->connecting_sta_ = {};
}

void ImprovBLEComponent::advertise_service_data_() {
  uint8_t service_data[IMPROV_SERVICE_DATA_SIZE] = {};
  service_data[0] = IMPROV_PROTOCOL_ID_1;  // PR
  service_data[1] = IMPROV_PROTOCOL_ID_2;  // IM
  service_data[2] = static_cast<uint8_t>(this->state_);
  service_data[3] = this->get_capabilities_();
  // service_data[4-7] are already 0 (Reserved)

  // Atomically set service data and disable name in advertising
  esp32_ble::global_ble->advertising_set_service_data_and_name(std::span<const uint8_t>(service_data), false);
}

void ImprovBLEComponent::update_advertising_type_() {
  uint32_t now = App.get_loop_component_start_time();

  // If we're advertising the device name and it's been more than NAME_ADVERTISING_DURATION, switch back to service data
  if (this->advertising_device_name_) {
    if (now - this->last_name_adv_time_ >= NAME_ADVERTISING_DURATION) {
      ESP_LOGV(TAG, "Switching back to service data advertising");
      this->advertising_device_name_ = false;
      // Restore service data advertising
      this->advertise_service_data_();
    }
    return;
  }

  // Check if it's time to advertise the device name (every NAME_ADVERTISING_INTERVAL)
  if (now - this->last_name_adv_time_ >= NAME_ADVERTISING_INTERVAL) {
    ESP_LOGV(TAG, "Switching to device name advertising");
    this->advertising_device_name_ = true;
    this->last_name_adv_time_ = now;

    // Atomically clear service data and enable name in advertising data
    esp32_ble::global_ble->advertising_set_service_data_and_name(std::span<const uint8_t>{}, true);
  }
}

void ImprovBLEComponent::request_advertising_() {
  if (this->advertising_requested_)
    return;
  this->advertising_requested_ = true;
  // Passive scanners only see the advertising packet
  esp32_ble::global_ble->advertising_set_priority_uuid(ESPBTUUID::from_raw(improv::SERVICE_UUID));
  esp32_ble::global_ble->advertising_start();
}

void ImprovBLEComponent::release_advertising_() {
  if (!this->advertising_requested_)
    return;
  this->advertising_requested_ = false;
  esp32_ble::global_ble->advertising_clear_priority_uuid();
  esp32_ble::global_ble->advertising_stop();
}

improv::State ImprovBLEComponent::get_initial_state_() const {
#ifdef USE_BINARY_SENSOR
  // If we have an authorizer, start in awaiting authorization state
  return this->authorizer_binary_sensor_ == nullptr ? improv::STATE_AUTHORIZED : improv::STATE_AWAITING_AUTHORIZATION;
#else
  // No binary_sensor support = no authorizer possible, start as authorized
  return improv::STATE_AUTHORIZED;
#endif
}

ImprovBLEComponent *global_improv_component = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::improv_ble

#endif
