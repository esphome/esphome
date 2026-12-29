#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_WIFI_NVS_TABLE

#include <cstdint>

// The current value of every setting, in the Wi-Fi driver
extern "C" uint8_t s_wifi_nvs[];  // NOLINT(readability-identifier-naming)

namespace esphome::esp32_wifi {

/// One setting as the driver lays it out: its name in the preferences, limits, default and where its value is.
struct NvsEntry {
  char key[32];
  uint8_t id;
  uint8_t type;
  uint16_t len;
  int32_t min;
  uint16_t max;
  int32_t default_value;
  void *value;
};
static_assert(sizeof(NvsEntry) == 52);

}  // namespace esphome::esp32_wifi

#endif  // USE_ESP32_WIFI_NVS_TABLE
