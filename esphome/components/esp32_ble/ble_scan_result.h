#pragma once

#ifdef USE_ESP32

#include <esp_gap_ble_api.h>

namespace esphome::esp32_ble {

// Structure for BLE scan results - only fields we actually use. The lengths come before ble_adv so a queued copy
// can stop after the used data; only the first adv_data_len + scan_rsp_len bytes of ble_adv are kept.
struct __attribute__((packed)) BLEScanResult {
  esp_bd_addr_t bda;
  uint8_t ble_addr_type;
  int8_t rssi;
  uint8_t adv_data_len;
  uint8_t scan_rsp_len;
  uint8_t search_evt;
  uint8_t reserved;  // puts ble_adv on a word boundary in BLEEvent
  uint8_t ble_adv[ESP_BLE_ADV_DATA_LEN_MAX + ESP_BLE_SCAN_RSP_DATA_LEN_MAX];
};  // 74 bytes vs ~400 bytes for full esp_ble_gap_cb_param_t

}  // namespace esphome::esp32_ble

#endif
