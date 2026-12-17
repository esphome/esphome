#pragma once
#include <esp_gap_ble_api.h>
#include <esp_gatts_api.h>

namespace esphome::gattslog {

// Logs every GATT write the server receives: handle, write type and bytes.
class GattsLog {
 public:
  // Drop the last connected central from the peripheral side
  void drop();
  void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);

 protected:
  esp_bd_addr_t bda_{};
};

}  // namespace esphome::gattslog
