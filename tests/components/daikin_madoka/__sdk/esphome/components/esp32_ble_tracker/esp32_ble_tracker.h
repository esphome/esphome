#pragma once

#ifdef DAIKIN_MADOKA_TEST_BLE
namespace esphome::esp32_ble_tracker {

enum class ClientState { IDLE, ESTABLISHED };
struct ESPBTUUID {
  static ESPBTUUID from_raw(const char *) { return {}; }
};

}  // namespace esphome::esp32_ble_tracker
#else
#include_next <esphome/components/esp32_ble_tracker/esp32_ble_tracker.h>
#endif
