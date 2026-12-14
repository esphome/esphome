#include "esp32_wifi.h"

#ifdef USE_ESP32

#include <esp_wifi.h>
#include <soc/soc_caps.h>  // SOC_WIFI_SUPPORT_5G

#include "esphome/core/log.h"

namespace esphome::esp32_wifi {

ESPHOME_LOG_TAG(TAG, "esp32_wifi");

// esp_wifi_get/set_protocol() fail on dual-band chips in the default band mode
#ifdef SOC_WIFI_SUPPORT_5G
static esp_err_t get_sta_protocol(uint8_t *protocol) {
  wifi_protocols_t protocols{};
  esp_err_t err = esp_wifi_get_protocols(WIFI_IF_STA, &protocols);
  *protocol = static_cast<uint8_t>(protocols.ghz_2g);
  return err;
}
static esp_err_t set_sta_protocol(uint8_t protocol) {
  wifi_protocols_t protocols{};
  esp_err_t err = esp_wifi_get_protocols(WIFI_IF_STA, &protocols);
  if (err != ESP_OK)
    return err;
  protocols.ghz_2g = protocol;
  return esp_wifi_set_protocols(WIFI_IF_STA, &protocols);
}
#else
static esp_err_t get_sta_protocol(uint8_t *protocol) { return esp_wifi_get_protocol(WIFI_IF_STA, protocol); }
static esp_err_t set_sta_protocol(uint8_t protocol) { return esp_wifi_set_protocol(WIFI_IF_STA, protocol); }
#endif

esp_err_t enable_long_range() {
  uint8_t protocol = 0;
  esp_err_t err = get_sta_protocol(&protocol);
  if (err != ESP_OK || (protocol & WIFI_PROTOCOL_LR))
    return err;
  err = set_sta_protocol(protocol | WIFI_PROTOCOL_LR);
  if (err != ESP_OK) {  // the driver rejects LR next to some protocols, such as 802.11ax
    ESP_LOGW(TAG, "Long Range not allowed with protocols 0x%02X, using 802.11b/g/n", protocol);
    err = set_sta_protocol(WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
  }
  return err;
}

bool long_range_enabled() {
  uint8_t protocol = 0;
  return get_sta_protocol(&protocol) == ESP_OK && (protocol & WIFI_PROTOCOL_LR);
}

}  // namespace esphome::esp32_wifi

#endif  // USE_ESP32
