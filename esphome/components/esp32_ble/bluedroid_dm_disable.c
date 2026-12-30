// Linker wraps for esp_bluedroid_disable() with a link up, which takes 5 s and loses about 1 KB of heap each time
// (espressif/esp-idf#19813): BTA DM is deregistered before the link-down arrives, so the disable never reaches the
// hardware-off path that frees the GATT client cache. The same fix as esp-idf 126d421cfc2, less its disable-timer
// change (static functions, not wrappable); drop once a release has it.

// Compiled only with Bluedroid's private headers (bluedroid_headers_cmake); static analysis skips it
#ifdef USE_ESP32_BLE_BLUEDROID_HEADERS

#include <stddef.h>

#include "bta/bta_sys.h"

// DM's hardware callback, the only one registered for BTA_SYS_HW_BLUETOOTH
static tBTA_SYS_HW_CBACK *dm_hw_cback = NULL;

void __real_bta_sys_hw_register(tBTA_SYS_HW_MODULE module, tBTA_SYS_HW_CBACK *cback);

// Runs on the Bluetooth host task. Deregister DM before it reports the disable done; BTA_EnableBluetooth() registers it
// again
static void dm_hw_cback_deregistering(tBTA_SYS_HW_EVT status) {
  if (status == BTA_SYS_HW_OFF_EVT) {
    bta_sys_deregister(BTA_ID_DM);
  }
  dm_hw_cback(status);
}

void __wrap_bta_sys_hw_register(tBTA_SYS_HW_MODULE module, tBTA_SYS_HW_CBACK *cback) {
  if (module == BTA_SYS_HW_BLUETOOTH) {
    dm_hw_cback = cback;
    cback = dm_hw_cback_deregistering;
  }
  __real_bta_sys_hw_register(module, cback);
}

// Keep DM registered while disabling, so bta_dm_acl_change() still gets the link-down and finishes the disable
void __wrap_bta_dm_sm_disable(void) {}

#endif  // USE_ESP32_BLE_BLUEDROID_HEADERS
