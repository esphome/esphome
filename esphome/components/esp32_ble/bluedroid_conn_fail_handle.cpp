// Linker wrap for a failed LE connection: Bluedroid ends the link with the event's handle, which means nothing on a
// failure, so a live link with that handle is dropped by the host but kept by the controller (esphome#23840).
// Drop once an ESP-IDF release has the fix (esphome/backlog#205).

#include "esphome/core/defines.h"

#ifdef USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE

#include "esphome/core/helpers.h"

namespace esphome::esp32_ble {

// No link has this handle: HCI handles stop at 0x0EFF and an unconnected link holds 0xFFFF
static constexpr uint16_t NO_LINK_HANDLE = 0xFFFE;

}  // namespace esphome::esp32_ble

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {

// tL2C_LCB is only compared with NULL
void *l2cu_find_lcb_by_handle(uint16_t handle);

// Releases without enhanced_v2 ignore the fourth argument register, so it is passed on and never read
void __real_btm_ble_conn_complete(uint8_t *p, uint16_t evt_len, bool enhanced, bool enhanced_v2);

// Runs on the Bluetooth host task. The event starts with the status, then the little-endian handle
void __wrap_btm_ble_conn_complete(uint8_t *p, uint16_t evt_len, bool enhanced, bool enhanced_v2) {
  if (evt_len >= 3 && p[0] != 0 && l2cu_find_lcb_by_handle(esphome::encode_uint16(p[2], p[1])) != nullptr) {
    esphome::put_le16(p + 1, esphome::esp32_ble::NO_LINK_HANDLE);
  }
  __real_btm_ble_conn_complete(p, evt_len, enhanced, enhanced_v2);
}

}  // extern "C"
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

#endif  // USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE
