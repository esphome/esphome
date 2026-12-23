#pragma once
// Host double: the GATTS events and fields BLEEvent stores
#include "esp_bt_defs.h"

enum esp_gatts_cb_event_t {
  ESP_GATTS_REG_EVT = 0,
  ESP_GATTS_READ_EVT = 1,
  ESP_GATTS_WRITE_EVT = 2,
  ESP_GATTS_CONNECT_EVT = 14,
  ESP_GATTS_DISCONNECT_EVT = 15,
};

union esp_ble_gatts_cb_param_t {
  struct gatts_write_evt_param {
    uint16_t conn_id;
    uint32_t trans_id;
    esp_bd_addr_t bda;
    uint16_t handle;
    uint16_t offset;
    bool need_rsp;
    bool is_prep;
    uint16_t len;
    uint8_t *value;
  } write;
  struct gatts_connect_evt_param {
    uint16_t conn_id;
    uint8_t link_role;
    esp_bd_addr_t remote_bda;
  } connect;
};
