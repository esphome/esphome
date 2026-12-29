#include "gattslog.h"

#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome::gattslog {

static const char *const TAG = "gattslog";

void GattsLog::drop() {
  esp_err_t err = esp_ble_gap_disconnect(this->bda_);
  ESP_LOGI(TAG, "SRV drop requested err=%d", err);
}

void GattsLog::gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                                   esp_ble_gatts_cb_param_t *param) {
  if (event == ESP_GATTS_CONNECT_EVT) {
    ESP_LOGI(TAG, "SRV CONNECT conn=%u", param->connect.conn_id);
    memcpy(this->bda_, param->connect.remote_bda, sizeof(this->bda_));
    return;
  }
  if (event == ESP_GATTS_DISCONNECT_EVT) {
    ESP_LOGI(TAG, "SRV DISCONNECT reason=0x%x", param->disconnect.reason);
    return;
  }
  if (event != ESP_GATTS_WRITE_EVT)
    return;
  char hex[3 * 32 + 1] = {0};
  size_t n = param->write.len > 32 ? 32 : param->write.len;
  for (size_t i = 0; i < n; i++)
    snprintf(hex + 3 * i, 4, "%02X ", param->write.value[i]);
  ESP_LOGI(TAG, "SRV WRITE handle=0x%04x type=%s len=%u prep=%u data=%s", param->write.handle,
           param->write.need_rsp ? LOG_STR_LITERAL("RSP") : LOG_STR_LITERAL("NO_RSP"), param->write.len,
           param->write.is_prep, hex);
}

}  // namespace esphome::gattslog
