#pragma once

// The include path is shared by all components in the host test binary.
#ifdef DAIKIN_MADOKA_TEST_BLE
#include <esp_gattc_api.h>
#include <vector>
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/core/helpers.h"

namespace esphome::ble_client {

struct BLEClient {
  std::vector<uint16_t> commands;
  bool accept{true};
  bool services_released{false};
  bool disconnected{false};
  unsigned registrations{0};

  bool write_char(uint16_t handle, const uint8_t *data, uint16_t length) {
    if (!this->accept || handle == 0 || length < 5)
      return false;
    this->commands.push_back(encode_uint16(data[3], data[4]));
    return true;
  }
  bool check_addr(int) const { return true; }
  bool check_err(esp_err_t err, const char *) const { return err == ESP_OK; }
  bool connected() const { return !this->disconnected; }
  uint16_t find_char_handle(esp32_ble_tracker::ESPBTUUID, esp32_ble_tracker::ESPBTUUID) const {
    return this->services_released ? 0 : 1;
  }
  int register_for_notify(uint16_t) {
    this->registrations++;
    return ESP_OK;
  }
  int get_remote_bda() const { return 0; }
  const char *address_str() const { return "test"; }
  void disconnect() { this->disconnected = true; }
};

struct BLEClientNode {
  virtual void gap_event_handler(esp_gap_ble_cb_event_t, esp_ble_gap_cb_param_t *) = 0;
  virtual void gattc_event_handler(esp_gattc_cb_event_t, esp_gatt_if_t, esp_ble_gattc_cb_param_t *) = 0;
  esp32_ble_tracker::ClientState node_state{esp32_ble_tracker::ClientState::IDLE};
  BLEClient *parent() { return this->parent_; }
  void set_ble_client_parent(BLEClient *parent) { this->parent_ = parent; }

 protected:
  BLEClient *parent_{nullptr};
};

}  // namespace esphome::ble_client
#else
#include_next <esphome/components/ble_client/ble_client.h>
#endif
