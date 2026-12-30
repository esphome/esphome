#include "notelog.h"

#include "esphome/core/log.h"

namespace esphome::notelog {

static const char *const TAG = "notelog";

void NoteLog::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_SEARCH_CMPL_EVT:
      ESP_LOGI(TAG, "CLI SEARCH_CMPL");
      break;
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
      ESP_LOGI(TAG, "CLI REG_FOR_NOTIFY handle=0x%04x status=%d", param->reg_for_notify.handle,
               param->reg_for_notify.status);
      break;
    case ESP_GATTC_NOTIFY_EVT:
      ESP_LOGI(TAG, "CLI NOTIFY handle=0x%04x len=%u first=0x%02X", param->notify.handle, param->notify.value_len,
               param->notify.value_len ? param->notify.value[0] : 0);
      break;
    case ESP_GATTC_WRITE_CHAR_EVT:
      ESP_LOGI(TAG, "CLI WRITE_CHAR_EVT handle=0x%04x status=%d", param->write.handle, param->write.status);
      break;
    case ESP_GATTC_DISCONNECT_EVT:
      ESP_LOGI(TAG, "CLI DISCONNECT_EVT");
      break;
    default:
      break;
  }
}

}  // namespace esphome::notelog
