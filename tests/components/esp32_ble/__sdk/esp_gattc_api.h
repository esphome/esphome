#pragma once
// Host double: the GATTC events and fields BLEEvent stores
#include "esp_bt_defs.h"

enum esp_gattc_cb_event_t {
  ESP_GATTC_REG_EVT = 0,
  ESP_GATTC_OPEN_EVT = 2,
  ESP_GATTC_READ_CHAR_EVT = 3,
  ESP_GATTC_WRITE_CHAR_EVT = 4,
  ESP_GATTC_CLOSE_EVT = 5,
  ESP_GATTC_NOTIFY_EVT = 10,
  ESP_GATTC_READ_DESCR_EVT = 16,
  ESP_GATTC_DISCONNECT_EVT = 41,
};

union esp_ble_gattc_cb_param_t {
  struct gattc_notify_evt_param {
    uint16_t conn_id;
    esp_bd_addr_t remote_bda;
    uint16_t handle;
    uint16_t value_len;
    uint8_t *value;
    bool is_notify;
  } notify;
  struct gattc_read_char_evt_param {
    esp_gatt_status_t status;
    uint16_t conn_id;
    uint16_t handle;
    uint8_t *value;
    uint16_t value_len;
  } read;
  struct gattc_disconnect_evt_param {
    int reason;
    uint16_t conn_id;
    esp_bd_addr_t remote_bda;
  } disconnect;
};
