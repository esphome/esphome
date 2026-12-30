// Linker wrap for a failed LE connection: Bluedroid ends the link with the event's handle, which means nothing on a
// failure, so a live link with that handle is dropped by the host but kept by the controller (esphome#23840), and
// after a cancel the classic ESP32's 0xFFFF matches the next waiting open, which never completes (esp-idf#19777).
// Drop once an ESP-IDF release has the fix (esphome/backlog#205).

#include "esphome/core/defines.h"

#ifdef USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE

#include "bluedroid_conn_fail_handle.h"

namespace esphome::esp32_ble {}

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {

// tL2C_LCB is only compared with NULL
void *l2cu_find_lcb_by_handle(uint16_t handle);

// Releases without enhanced_v2 ignore the fourth argument register, so it is passed on and never read
void __real_btm_ble_conn_complete(uint8_t *p, uint16_t evt_len, bool enhanced, bool enhanced_v2);

// Runs on the Bluetooth host task
void __wrap_btm_ble_conn_complete(uint8_t *p, uint16_t evt_len, bool enhanced, bool enhanced_v2) {
  esphome::esp32_ble::clear_failed_connection_handle(
      p, evt_len, [](uint16_t handle) { return l2cu_find_lcb_by_handle(handle) != nullptr; });
  __real_btm_ble_conn_complete(p, evt_len, enhanced, enhanced_v2);
}

}  // extern "C"
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif  // USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE
