#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_WIFI_NVS_FLASH_TABLE)

namespace esphome::wifi {

/// Log whether the Wi-Fi driver reads its settings table from flash. Call after esp_wifi_init().
void log_wifi_nvs_table();

}  // namespace esphome::wifi

#endif  // USE_ESP32 && USE_WIFI_NVS_FLASH_TABLE
