#pragma once

#ifdef USE_ESP32

#include <esp_err.h>

namespace esphome::esp32_wifi {

/// Add Espressif Long Range to the station's 2.4 GHz protocols, keeping the others where the driver allows.
/// Set it before esp_wifi_start() where possible; a later change makes a connecting station miss its first attempt.
esp_err_t enable_long_range();
/// Whether the station's 2.4 GHz protocols include Long Range.
bool long_range_enabled();

}  // namespace esphome::esp32_wifi

#endif  // USE_ESP32
