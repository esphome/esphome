#include "espnow_platform.h"

#ifdef USE_ESP32

#include "espnow_component.h"

#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <soc/soc_caps.h>  // SOC_WIFI_SUPPORT_5G

#include <cstring>

namespace esphome::espnow::platform {

static void on_data_received(const esp_now_recv_info_t *info, const uint8_t *data, int size) {
  global_esp_now->packet_received(info->src_addr, info->des_addr, data, size, info->rx_ctrl->rssi,
                                  info->rx_ctrl->timestamp);
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
static void on_send_report(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  global_esp_now->send_reported(info->des_addr, status);
}
#else
static void on_send_report(const uint8_t *mac_addr, esp_now_send_status_t status) {
  global_esp_now->send_reported(mac_addr, status);
}
#endif

void init_radio() {
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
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

#ifdef USE_ESPNOW_LONG_RANGE
// Station 2.4 GHz protocols; esp_wifi_get/set_protocol() fail on dual-band chips in the default band mode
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

// Only used while Wi-Fi is off: with no access point link to keep, a fixed set (as in the IDF example) is fine
esp_err_t enable_long_range() {
  return set_sta_protocol(WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
}

bool long_range_active() {
  uint8_t protocol = 0;
  return get_sta_protocol(&protocol) == ESP_OK && (protocol & WIFI_PROTOCOL_LR);
}
#endif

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
