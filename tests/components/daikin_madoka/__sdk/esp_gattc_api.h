#pragma once

#ifdef DAIKIN_MADOKA_TEST_BLE
#include <cstdint>

using esp_err_t = int;
using esp_gatt_if_t = int;
enum esp_gattc_cb_event_t {
  ESP_GATTC_DISCONNECT_EVT,
  ESP_GATTC_CLOSE_EVT,
  ESP_GATTC_WRITE_DESCR_EVT,
  ESP_GATTC_SEARCH_CMPL_EVT,
  ESP_GATTC_REG_FOR_NOTIFY_EVT,
  ESP_GATTC_NOTIFY_EVT,
};
struct esp_ble_gattc_cb_param_t {
  struct {
    int status;
  } write;
  struct {
    uint16_t handle;
    int status;
  } reg_for_notify;
  struct {
    uint16_t handle;
    uint8_t *value;
    uint16_t value_len;
  } notify;
};

enum esp_gap_ble_cb_event_t { ESP_GAP_BLE_NC_REQ_EVT, ESP_GAP_BLE_AUTH_CMPL_EVT };
struct esp_ble_gap_cb_param_t {
  struct {
    struct {
      int bd_addr;
      uint32_t passkey;
    } key_notif;
    struct {
      int bd_addr;
      bool success;
      uint8_t fail_reason;
    } auth_cmpl;
  } ble_security;
};

static constexpr int ESP_OK = 0;
static constexpr int ESP_GATT_OK = 0;
static constexpr int ESP_BLE_SEC_ENCRYPT_MITM = 1;
inline int esp_ble_set_encryption(int, int) { return ESP_OK; }
inline esp_err_t esp_ble_confirm_reply(int, bool) { return ESP_OK; }
#else
#include_next <esp_gattc_api.h>
#endif
