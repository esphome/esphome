#include "genibus_ble.h"

#ifdef USE_ESP32

#include "esphome/core/log.h"

#include "write_chunks.h"

namespace esphome::genibus_ble {

ESPHOME_LOG_TAG(TAG, "genibus_ble");

// The GENI service and its characteristic 859cffd1-036e-432a-aa28-1a0085b87ba9 (bytes in reverse order)
static const espbt::ESPBTUUID GENI_SERVICE_UUID = espbt::ESPBTUUID::from_uint16(0xFE5D);
static const espbt::ESPBTUUID GENI_CHARACTERISTIC_UUID = espbt::ESPBTUUID::from_raw(
    {0xA9, 0x7B, 0xB8, 0x85, 0x00, 0x1A, 0x28, 0xAA, 0x2A, 0x43, 0x6E, 0x03, 0xD1, 0xFF, 0x9C, 0x85});
// The payload of one write with the default ATT MTU of 23
static constexpr size_t CHUNK_SIZE = 20;
// How long the link settles after notifications are on before the first request
static constexpr uint32_t SETTLE_MS = 500;
// How long the link may take from the connection until it is up: discovery, notifications, encryption, settling
static constexpr uint32_t SETUP_TIMEOUT_MS = 10000;

void GenibusBLE::dump_config() {
  ESP_LOGCONFIG(TAG, "GENIbus BLE:\n  Address: %s", this->parent_->address_str());
  GenibusBus::dump_config();
}

void GenibusBLE::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                     esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_OPEN_EVT:
      // Also sent for an open on a link that is already up, which sends no CONNECT
      if (!this->node_connected_())
        break;
      // Start clean even if the last connection ended without CLOSE or got stuck in its setup
      this->link_down_();
      this->set_timeout(SETUP_TIMEOUT_ID, SETUP_TIMEOUT_MS, [this]() {
        if (this->node_connected_()) {
          this->link_fault_(LOG_STR("Connection setup timed out"));
        } else {
          this->link_down_();
        }
      });
      // The pump answers only on an encrypted link
      if (this->parent_->pair() != ESP_OK)
        this->link_fault_(LOG_STR("Starting encryption failed"));
      break;
    case ESP_GATTC_SEARCH_CMPL_EVT: {
      // A link that is already being closed, for example after a failed pairing
      if (!this->node_connected_())
        break;
      auto *chr = this->parent_->get_characteristic(GENI_SERVICE_UUID, GENI_CHARACTERISTIC_UUID);
      if (chr == nullptr) {
        this->link_fault_(LOG_STR("No GENI characteristic"));
        break;
      }
      // Look the descriptor up now: ble_client frees the GATT cache once every node is established
      auto *descr = this->parent_->get_config_descriptor(chr->handle);
      if (descr == nullptr) {
        this->link_fault_(LOG_STR("No notification descriptor"));
        break;
      }
      this->link_.set_handles(chr->handle, descr->handle);
      if (this->parent_->register_for_notify(chr->handle) != ESP_OK)
        this->link_fault_(LOG_STR("Notify registration failed"));
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
      if (!this->node_connected_() || !this->link_.is_ours(param->reg_for_notify.handle))
        break;
      if (param->reg_for_notify.status != ESP_GATT_OK) {
        this->link_fault_(LOG_STR("Notify registration failed"));
        break;
      }
      // BLEClientBase has just requested the descriptor write in this event, using the GATT cache
      this->node_state = espbt::ClientState::ESTABLISHED;
      break;
    case ESP_GATTC_WRITE_DESCR_EVT:
      if (param->write.conn_id != this->parent_->get_conn_id() || !this->link_.is_our_descriptor(param->write.handle))
        break;
      // Only the pump's write response tells that notifications are on
      if (param->write.status != ESP_GATT_OK) {
        this->link_fault_(LOG_STR("Enabling notifications failed"));
        break;
      }
      // The pump drops requests sent soon after notifications are on: on an ALPHA3, 10 connections each lost
      // 4 to 5 requests with waits of 0 to 200 ms and none with 300 and 500 ms. A disconnect cancels the wait.
      if (this->link_.settle()) {
        this->set_timeout(SETTLE_TIMEOUT_ID, SETTLE_MS, [this]() {
          if (this->link_.settled())
            this->link_up_();
        });
      }
      break;
    case ESP_GATTC_WRITE_CHAR_EVT:
      // A queued write that failed; CONGESTED still sent the data
      if (param->write.status != ESP_GATT_OK && param->write.status != ESP_GATT_CONGESTED &&
          param->write.conn_id == this->parent_->get_conn_id() && this->link_.is_ours(param->write.handle))
        this->write_failed_();
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (this->link_.accepts(param->notify.handle))
        this->receive_bytes({param->notify.value, param->notify.value_len});
      break;
    // A passive disconnect sends DISCONNECT, then CLOSE; an active one may send only CLOSE
    case ESP_GATTC_DISCONNECT_EVT:
    case ESP_GATTC_CLOSE_EVT:
      this->link_down_();
      break;
    default:
      break;
  }
}

void GenibusBLE::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  if (event != ESP_GAP_BLE_AUTH_CMPL_EVT || !this->parent_->check_addr(param->ble_security.auth_cmpl.bd_addr))
    return;
  if (param->ble_security.auth_cmpl.success) {
    if (this->link_.encrypted())
      this->link_up_();
    return;
  }
  // A late result of an earlier connection
  const auto state = this->parent_->state();
  if (state != espbt::ClientState::CONNECTED && state != espbt::ClientState::ESTABLISHED)
    return;
  // esp32_ble_client logs the reason. Without encryption the pump does not answer, so free its only connection. The
  // docs must not tell users to hold the Connect button: 2 s change the control mode of an ALPHA3 (manual, 7.10).
  this->link_fault_(LOG_STR("Pairing failed"));
}

void GenibusBLE::loop() {
  // Called by the component loop and by ble_client, which also runs it when the client went idle without CLOSE
  if (this->link_.is_active() && !this->node_connected_())
    this->link_down_();
  if (this->is_in_loop_state())
    GenibusBus::loop();
}

bool GenibusBLE::is_connected() const {
  // BLE stack shutdown and the DISCONNECTING timeout set the client idle without CLOSE
  return this->link_.is_up() && this->node_state == espbt::ClientState::ESTABLISHED;
}

bool GenibusBLE::write_frame(std::span<const uint8_t> frame) {
  if (!this->is_connected())
    return false;
  return write_in_chunks(frame, CHUNK_SIZE, [this](std::span<const uint8_t> chunk) {
    // The API does not write through the pointer
    esp_err_t err = esp_ble_gattc_write_char(this->parent_->get_gattc_if(), this->parent_->get_conn_id(),
                                             this->link_.handle(), chunk.size(), const_cast<uint8_t *>(chunk.data()),
                                             ESP_GATT_WRITE_TYPE_NO_RSP, ESP_GATT_AUTH_REQ_NONE);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "[%s] Write failed: %s", this->parent_->address_str(), esp_err_to_name(err));
    }
    return err == ESP_OK;
  });
}

void GenibusBLE::link_up_() {
  if (!this->link_.is_ready() || this->node_state != espbt::ClientState::ESTABLISHED)
    return;
  this->cancel_timeout(SETUP_TIMEOUT_ID);
  if (this->link_.up())
    this->status_clear_warning();
  ESP_LOGI(TAG, "[%s] Connected", this->parent_->address_str());
  this->connection_established_();
}

void GenibusBLE::link_down_() {
  this->cancel_timeout(SETTLE_TIMEOUT_ID);
  this->cancel_timeout(SETUP_TIMEOUT_ID);
  if (!this->link_.down())
    return;
  ESP_LOGI(TAG, "[%s] Disconnected", this->parent_->address_str());
  this->connection_lost_();
  // A timeout just before the link dropped is no fault; without a link no transaction would clear it
  if (!this->link_.has_fault())
    this->status_clear_warning();
}

void GenibusBLE::link_fault_(const LogString *reason) {
  this->cancel_timeout(SETTLE_TIMEOUT_ID);
  this->cancel_timeout(SETUP_TIMEOUT_ID);
  if (this->link_.fault()) {
    ESP_LOGW(TAG, "[%s] %s, disconnecting", this->parent_->address_str(), LOG_STR_ARG(reason));
    this->status_set_warning(reason);
  } else {
    ESP_LOGD(TAG, "[%s] %s, disconnecting", this->parent_->address_str(), LOG_STR_ARG(reason));
  }
  // Free the pump's only connection for the Grundfos GO app; ble_client reconnects when auto_connect is on
  this->parent_->disconnect();
}

}  // namespace esphome::genibus_ble

#endif  // USE_ESP32
