#pragma once
// Host double of the ESP-IDF Bluetooth types BLEEvent copies; field names match, sizes follow the host ABI
#include <cstdint>

using esp_bd_addr_t = uint8_t[6];
enum esp_bt_status_t { ESP_BT_STATUS_SUCCESS = 0, ESP_BT_STATUS_FAIL = 1 };
using esp_gatt_if_t = uint8_t;
enum esp_gatt_status_t { ESP_GATT_OK = 0, ESP_GATT_ERROR = 0x85 };
