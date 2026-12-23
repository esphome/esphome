#pragma once
// Host double: the GAP events and fields BLEEvent stores
#include "esp_bt_defs.h"

static constexpr int ESP_BLE_ADV_DATA_LEN_MAX = 31;
static constexpr int ESP_BLE_SCAN_RSP_DATA_LEN_MAX = 31;

enum esp_gap_ble_cb_event_t {
  ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT = 0,
  ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT,
  ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT,
  ESP_GAP_BLE_SCAN_RESULT_EVT,
  ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT,
  ESP_GAP_BLE_SCAN_RSP_DATA_RAW_SET_COMPLETE_EVT,
  ESP_GAP_BLE_ADV_START_COMPLETE_EVT,
  ESP_GAP_BLE_SCAN_START_COMPLETE_EVT,
  ESP_GAP_BLE_AUTH_CMPL_EVT,
  ESP_GAP_BLE_PASSKEY_REQ_EVT,
  ESP_GAP_BLE_PASSKEY_NOTIF_EVT,
  ESP_GAP_BLE_SEC_REQ_EVT,
  ESP_GAP_BLE_NC_REQ_EVT,
  ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT,
  ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT,
  ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT,
};

enum esp_gap_search_evt_t { ESP_GAP_SEARCH_INQ_RES_EVT = 0, ESP_GAP_SEARCH_INQ_CMPL_EVT = 1 };
enum esp_ble_addr_type_t { BLE_ADDR_TYPE_PUBLIC = 0, BLE_ADDR_TYPE_RANDOM = 1 };

struct esp_ble_sec_key_notif_t {
  esp_bd_addr_t bd_addr;
  uint32_t passkey;
};
struct esp_ble_sec_req_t {
  esp_bd_addr_t bd_addr;
};
struct esp_ble_auth_cmpl_t {
  esp_bd_addr_t bd_addr;
  bool key_present;
  uint8_t key[16];
  uint8_t key_type;
  bool success;
  uint8_t fail_reason;
  esp_ble_addr_type_t addr_type;
  uint8_t auth_mode;
};
union esp_ble_sec_t {
  esp_ble_sec_key_notif_t key_notif;
  esp_ble_sec_req_t ble_req;
  esp_ble_auth_cmpl_t auth_cmpl;
};

union esp_ble_gap_cb_param_t {
  struct ble_scan_result_evt_param {
    esp_gap_search_evt_t search_evt;
    esp_bd_addr_t bda;
    esp_ble_addr_type_t ble_addr_type;
    int rssi;
    uint8_t ble_adv[ESP_BLE_ADV_DATA_LEN_MAX + ESP_BLE_SCAN_RSP_DATA_LEN_MAX];
    uint8_t adv_data_len;
    uint8_t scan_rsp_len;
  } scan_rst;
  struct ble_scan_param_cmpl_evt_param {
    esp_bt_status_t status;
  } scan_param_cmpl;
  struct ble_scan_start_cmpl_evt_param {
    esp_bt_status_t status;
  } scan_start_cmpl;
  struct ble_scan_stop_cmpl_evt_param {
    esp_bt_status_t status;
  } scan_stop_cmpl;
  struct ble_adv_data_cmpl_evt_param {
    esp_bt_status_t status;
  } adv_data_cmpl;
  struct ble_scan_rsp_data_cmpl_evt_param {
    esp_bt_status_t status;
  } scan_rsp_data_cmpl;
  struct ble_adv_data_raw_cmpl_evt_param {
    esp_bt_status_t status;
  } adv_data_raw_cmpl;
  struct ble_scan_rsp_data_raw_cmpl_evt_param {
    esp_bt_status_t status;
  } scan_rsp_data_raw_cmpl;
  struct ble_adv_start_cmpl_evt_param {
    esp_bt_status_t status;
  } adv_start_cmpl;
  struct ble_adv_stop_cmpl_evt_param {
    esp_bt_status_t status;
  } adv_stop_cmpl;
  struct ble_read_rssi_cmpl_evt_param {
    esp_bt_status_t status;
    int8_t rssi;
    esp_bd_addr_t remote_addr;
  } read_rssi_cmpl;
  esp_ble_sec_t ble_security;
};
