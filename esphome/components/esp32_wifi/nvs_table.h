#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_WIFI_NVS_TABLE

#include <cstddef>
#include <cstdint>

namespace esphome::esp32_wifi {

/// One setting as the driver lays it out: its name in the preferences, limits, default and where its value is.
/// The layout is not trusted: every boot compares all bytes with the driver's own table before this one is used.
struct WifiSetting {
  char key[32];
  uint8_t id;
  uint8_t type;
  uint16_t len;
  int32_t min;
  uint16_t max;
  int32_t default_value;
  void *value;
};
static_assert(sizeof(WifiSetting) == 52);

// From make_nvs_table.py
extern const WifiSetting NVS_TABLE[];
extern const size_t NVS_TABLE_SIZE;

}  // namespace esphome::esp32_wifi

#endif  // USE_ESP32_WIFI_NVS_TABLE
