// HCI trace for the 2M PHY latch (esphome#23518): wraps the VHCI send/receive path between Bluedroid and the
// controller and logs every command except ACL data plus the connection-related events (advertising reports are only
// counted). Also wraps the GAP callback to log PHY events. Needs -Wl,--wrap for the three functions below.
#pragma once
#include <atomic>
#include <cstdio>
#include <esp_bt.h>
#include <esp_bt_main.h>
#include <esp_gap_ble_api.h>
#include "esphome/core/log.h"

extern "C" void btm_ble_inter_set(bool extble_inter);
extern "C" bool btm_ble_inter_get(void);

namespace phytrace {
static const esp_vhci_host_callback_t *real_cb = nullptr;
static esp_vhci_host_callback_t shim_cb;
static esp_gap_ble_cb_t real_gap = nullptr;
static std::atomic<uint32_t> adv_reports{0};
static std::atomic<uint32_t> cmds{0};
static std::atomic<uint32_t> disallowed{0};

static void hexs(char *out, size_t cap, const uint8_t *d, uint16_t len) {
  size_t o = 0;
  for (uint16_t i = 0; i < len && o + 3 < cap; i++)
    o += snprintf(out + o, cap - o, "%02x", d[i]);
  out[o] = 0;
}

static bool quiet_cmd(uint16_t op) {
  // LE set scan params/enable and the extended variants are logged; ACL buffer and host num completed are not
  return op == 0x0c35 || op == 0xfd0a;  // Host Number Of Completed Packets, a vendor command sent every 200 ms
}

static int recv_shim(uint8_t *data, uint16_t len) {
  if (len >= 3 && data[0] == 0x04) {
    uint8_t ev = data[1];
    if (ev == 0x3e && len >= 4 && (data[3] == 0x02 || data[3] == 0x0d || data[3] == 0x0b)) {
      adv_reports++;
    } else if (ev == 0x13) {
      // Number Of Completed Packets
    } else if (ev == 0x0e && len >= 7 && (uint16_t) (data[4] | (data[5] << 8)) == 0x0c35) {
    } else {
      char h[100];
      hexs(h, sizeof(h), data + 1, len - 1 > 48 ? 48 : len - 1);
      if (ev == 0x0f && len >= 7 && data[3] == 0x0c) {
        disallowed++;
        ESP_LOGW("hci", "EVT %s  <-- Command Status Cmd Disallowed opcode=0x%04x", h, data[5] | (data[6] << 8));
      } else {
        ESP_LOGI("hci", "EVT %s", h);
      }
    }
  }
  return real_cb->notify_host_recv(data, len);
}
static void avail_shim() { real_cb->notify_host_send_available(); }

static void gap_shim(esp_gap_ble_cb_event_t e, esp_ble_gap_cb_param_t *p) {
  switch (e) {
#if CONFIG_BT_BLE_50_FEATURES_SUPPORTED
    case ESP_GAP_BLE_PHY_UPDATE_COMPLETE_EVT:
      ESP_LOGI("phytrace", "GAP PHY_UPDATE status=%d %02X:%02X tx=%d rx=%d", p->phy_update.status, p->phy_update.bda[4],
               p->phy_update.bda[5], p->phy_update.tx_phy, p->phy_update.rx_phy);
      break;
    case ESP_GAP_BLE_READ_PHY_COMPLETE_EVT:
      ESP_LOGI("phytrace", "GAP READ_PHY status=%d %02X:%02X tx=%d rx=%d", p->read_phy.status, p->read_phy.bda[4],
               p->read_phy.bda[5], p->read_phy.tx_phy, p->read_phy.rx_phy);
      break;
    case ESP_GAP_BLE_SET_PREFERRED_PHY_COMPLETE_EVT:
      ESP_LOGI("phytrace", "GAP SET_PREFERRED_PHY status=%d", p->set_perf_phy.status);
      break;
    case ESP_GAP_BLE_SET_PREFERRED_DEFAULT_PHY_COMPLETE_EVT:
      ESP_LOGI("phytrace", "GAP SET_PREFERRED_DEFAULT_PHY status=%d", p->set_perf_def_phy.status);
      break;
#endif
    default:
      break;
  }
  real_gap(e, p);
}

static bool parse_mac(const std::string &s, esp_bd_addr_t out) {
  unsigned b[6];
  if (sscanf(s.c_str(), "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
    return false;
  for (int i = 0; i < 6; i++)
    out[i] = b[i];
  return true;
}

// mode 1 = 1M only, 2 = 2M only, 3 = 1M|2M
inline void set_phy(const std::string &addr, int mode) {
#if CONFIG_BT_BLE_50_FEATURES_SUPPORTED
  esp_bd_addr_t a;
  if (!parse_mac(addr, a)) {
    ESP_LOGW("phytrace", "bad addr %s", addr.c_str());
    return;
  }
  esp_err_t r = esp_ble_gap_set_preferred_phy(a, 0, mode, mode, ESP_BLE_GAP_PHY_OPTIONS_NO_PREF);
  ESP_LOGI("phytrace", "esp_ble_gap_set_preferred_phy(%s, %d) = %d", addr.c_str(), mode, r);
#else
  ESP_LOGW("phytrace", "set_phy needs BLE 5.0 features");
#endif
}
inline void read_phy(const std::string &addr) {
#if CONFIG_BT_BLE_50_FEATURES_SUPPORTED
  esp_bd_addr_t a;
  if (parse_mac(addr, a)) {
    ESP_LOGI("phytrace", "esp_ble_gap_read_phy = %d", esp_ble_gap_read_phy(a));
  } else {
    ESP_LOGW("phytrace", "read_phy: bad address %s", addr.c_str());
  }
#else
  ESP_LOGW("phytrace", "read_phy needs BLE 5.0 features");
#endif
}
inline void default_phy(int mode) {
#if CONFIG_BT_BLE_50_FEATURES_SUPPORTED
  ESP_LOGI("phytrace", "esp_ble_gap_set_preferred_default_phy(%d) = %d", mode,
           esp_ble_gap_set_preferred_default_phy(mode, mode));
#else
  ESP_LOGW("phytrace", "default_phy needs BLE 5.0 features");
#endif
}
inline void host_cycle() {
  esp_err_t a = esp_bluedroid_disable();
  esp_err_t b = esp_bluedroid_enable();
  ESP_LOGI("phytrace", "RECOVER host: bluedroid_disable=%d enable=%d", a, b);
}
inline void ctrl_cycle() {
  esp_err_t a = esp_bluedroid_disable();
  esp_err_t b = esp_bt_controller_disable();
  esp_err_t c = esp_bt_controller_enable(ESP_BT_MODE_BLE);
  esp_err_t d = esp_bluedroid_enable();
  ESP_LOGI("phytrace", "RECOVER controller: bluedroid_disable=%d ctrl_disable=%d ctrl_enable=%d bluedroid_enable=%d", a,
           b, c, d);
}
inline void inter_reset() {
  ESP_LOGI("phytrace", "RECOVER btm_ble_inter_set(false), was %d", btm_ble_inter_get());
  btm_ble_inter_set(false);
}
inline void stats() {
  ESP_LOGI("phytrace", "STATS adv_reports=%u disallowed=%u cmds=%u ble50_inter=%d", (unsigned) adv_reports.load(),
           (unsigned) disallowed.load(), (unsigned) cmds.load(), btm_ble_inter_get());
}
}  // namespace phytrace

extern "C" {
void __real_esp_vhci_host_send_packet(uint8_t *data, uint16_t len);
esp_err_t __real_esp_vhci_host_register_callback(const esp_vhci_host_callback_t *callback);
esp_err_t __real_esp_ble_gap_register_callback(esp_gap_ble_cb_t cb);
void __wrap_esp_vhci_host_send_packet(uint8_t *data, uint16_t len) {
  if (len >= 4 && data[0] == 0x01) {
    uint16_t op = data[1] | (data[2] << 8);
    phytrace::cmds++;
    if (!phytrace::quiet_cmd(op)) {
      char h[120];
      phytrace::hexs(h, sizeof(h), data + 1, len - 1 > 58 ? 58 : len - 1);
      ESP_LOGI("hci", "CMD %s", h);
    }
  }
  __real_esp_vhci_host_send_packet(data, len);
}
esp_err_t __wrap_esp_vhci_host_register_callback(const esp_vhci_host_callback_t *callback) {
  phytrace::real_cb = callback;
  phytrace::shim_cb.notify_host_send_available = phytrace::avail_shim;
  phytrace::shim_cb.notify_host_recv = phytrace::recv_shim;
  return __real_esp_vhci_host_register_callback(&phytrace::shim_cb);
}
esp_err_t __wrap_esp_ble_gap_register_callback(esp_gap_ble_cb_t cb) {
  phytrace::real_gap = cb;
  return __real_esp_ble_gap_register_callback(phytrace::gap_shim);
}
}
