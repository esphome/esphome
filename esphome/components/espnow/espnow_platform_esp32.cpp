#include "espnow_platform.h"

#ifdef USE_ESP32

#include "espnow_component.h"

#ifdef USE_ESPNOW_LONG_RANGE
#include "esphome/components/esp32_wifi/esp32_wifi.h"
#include "esphome/core/log.h"
#endif

#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_wifi.h>

#include <cstring>

namespace esphome::espnow::platform {

#ifdef USE_ESPNOW_LONG_RANGE
ESPHOME_LOG_TAG(TAG, "espnow");
#endif

static void on_data_received(const esp_now_recv_info_t *info, const uint8_t *data, int size) {
  global_esp_now->packet_received(info->src_addr, info->des_addr, data, size, info->rx_ctrl->rssi,
                                  info->rx_ctrl->timestamp);
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
static void on_send_report(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  global_esp_now->send_reported(status);
}
#else
static void on_send_report(const uint8_t *mac_addr, esp_now_send_status_t status) {
  global_esp_now->send_reported(status);
}
#endif

void init_radio(uint8_t /*channel*/) {
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
#ifdef USE_ESP32_HOSTED
  // esp_wifi_get_mode() asks the co-processor, whose Wi-Fi keeps running when only this chip restarts, but the host
  // library needs esp_wifi_init() once per boot; a second call returns ESP_ERR_INVALID_STATE
  esp_err_t init_err = esp_wifi_init(&cfg);
  if (init_err != ESP_ERR_INVALID_STATE)
    ESP_ERROR_CHECK(init_err);
#else
  wifi_mode_t mode;
  if (esp_wifi_get_mode(&mode) == ESP_ERR_WIFI_NOT_INIT)  // disable() leaves it set up; a second init fails
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
#endif
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
#ifdef USE_ESPNOW_LONG_RANGE
  // With wifi, the wifi component sets it
  esp_err_t lr_err = esp32_wifi::enable_long_range();
  if (lr_err != ESP_OK) {
    ESP_LOGE(TAG, "Enabling Long Range failed: %s", esp_err_to_name(lr_err));
  }
#endif
  ESP_ERROR_CHECK(esp_wifi_start());
  ESP_ERROR_CHECK(esp_wifi_disconnect());
}

void set_channel(uint8_t channel) {
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
}

uint8_t get_channel() {
  uint8_t channel = 0;
  wifi_second_chan_t second;
  esp_wifi_get_channel(&channel, &second);
  return channel;
}

void read_mac(uint8_t *mac) { esp_wifi_get_mac(WIFI_IF_STA, mac); }

esp_err_t init() {
  esp_err_t err = esp_now_init();
  if (err == ESP_OK) {
    err = esp_now_register_recv_cb(on_data_received);
  }
  if (err == ESP_OK) {
    err = esp_now_register_send_cb(on_send_report);
  }
  return err;
}

esp_err_t deinit() {
  esp_now_unregister_recv_cb();
  esp_now_unregister_send_cb();
  return esp_now_deinit();
}

uint32_t get_version() {
  uint32_t version = 0;
  esp_now_get_version(&version);
  return version;
}

bool peer_exists(const uint8_t *mac) { return esp_now_is_peer_exist(mac); }

esp_err_t add_peer(const uint8_t *mac) {
  esp_now_peer_info_t peer_info = {};
  peer_info.ifidx = WIFI_IF_STA;
  memcpy(peer_info.peer_addr, mac, ESP_NOW_ETH_ALEN);
  return esp_now_add_peer(&peer_info);
}

esp_err_t del_peer(const uint8_t *mac) { return esp_now_del_peer(mac); }

// Peers are added on channel 0, which ESP-IDF treats as whatever channel the radio is on
void rebind_peers() {}

#ifdef USE_ESPNOW_DATA_RATE
struct RateConfig {
  wifi_phy_mode_t phymode;
  wifi_phy_rate_t rate;
};
// Indexed by ESPNowDataRate
static constexpr RateConfig RATE_CONFIGS[] = {
    {WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L},
    {WIFI_PHY_MODE_LR, WIFI_PHY_RATE_LORA_500K},
    {WIFI_PHY_MODE_LR, WIFI_PHY_RATE_LORA_250K},
};

esp_err_t set_peer_rate(const uint8_t *mac, ESPNowDataRate rate) {
  const RateConfig &entry = RATE_CONFIGS[static_cast<uint8_t>(rate)];
  esp_now_rate_config_t config = {};
  config.phymode = entry.phymode;
  config.rate = entry.rate;
  return esp_now_set_peer_rate_config(mac, &config);
}
#endif

esp_err_t send(const uint8_t *mac, const uint8_t *data, uint16_t size) { return esp_now_send(mac, data, size); }

}  // namespace esphome::espnow::platform

#endif  // USE_ESP32
