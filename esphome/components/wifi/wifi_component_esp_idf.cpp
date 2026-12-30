#include "wifi_component.h"
#include "expected_disconnect.h"
#include "esphome/components/network/util.h"

#ifdef USE_WIFI
#ifdef USE_ESP32

#include <esp_event.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <esp_wifi_types.h>
#ifdef USE_WIFI_TX_BACKLOG
#include <esp_private/wifi.h>  // esp_wifi_set_tx_done_cb()
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <memory>
#include <utility>
#ifdef USE_WIFI_WPA2_EAP
#include <esp_eap_client.h>
#endif

#ifdef USE_WIFI_DPP
#include <esp_dpp.h>
#endif

#ifdef USE_WIFI_AP
#include "dhcpserver/dhcpserver.h"
#endif  // USE_WIFI_AP

#ifdef USE_CAPTIVE_PORTAL
#include "esphome/components/captive_portal/captive_portal.h"
#endif

#include "lwip/apps/sntp.h"
#include "lwip/dns.h"
#include "lwip/err.h"
#if USE_NETWORK_IPV6 || defined(USE_WIFI_LEASE_CACHE) || defined(USE_WIFI_TX_BACKLOG)
#include <esp_netif_net_stack.h>  // esp_netif_get_netif_impl()
#include "lwip/netif.h"
#endif
#if !USE_NETWORK_IPV4
#include "lwip/dhcp6.h"
#endif
#ifdef USE_WIFI_LEASE_CACHE
#include <esp_rtc_time.h>  // esp_rtc_get_time_us() -- RTC-domain clock for lease age
#include "lwip/dhcp.h"
#endif

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"

#ifdef USE_WIFI_LONG_RANGE
#include "esphome/components/esp32_wifi/esp32_wifi.h"
#endif

namespace esphome::wifi {

ESPHOME_LOG_TAG(TAG, "wifi_esp32");

static EventGroupHandle_t s_wifi_event_group;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static esp_netif_t *s_sta_netif = nullptr;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#ifdef USE_WIFI_AP
static esp_netif_t *s_ap_netif = nullptr;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif                                        // USE_WIFI_AP
static bool s_sta_connected = false;          // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_sta_connect_not_found = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_sta_connect_error = false;      // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_sta_connecting = false;         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_wifi_started = false;           // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// Scans whose end is not reported yet; a new scan replaces a running one, which then reports a failure
static uint8_t s_scans_pending = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#ifdef USE_WIFI_TX_BACKLOG
// Station frames handed to the driver and frames it finished (sent or given up). Their difference less the baseline
// is the frames waiting in the driver.
static std::atomic<uint32_t> s_tx_accepted{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static std::atomic<uint32_t> s_tx_done{0};      // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// Main loop only. Set at each connect: frames lost in a disconnect never finish.
static uint32_t s_tx_baseline{0};               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool s_tx_backlog_installed = false;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static netif_linkoutput_fn s_sta_linkoutput{};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// Main loop only. The done and accepted counts at the last poll that saw a frame finish or none go in, and when;
// a working link refuses frames once its transmit buffers (32 by default) are full, but one whose callback was
// taken keeps accepting them.
static uint32_t s_tx_done_seen{0};                      // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t s_tx_accepted_seen{0};                  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t s_tx_unfinished_since{0};               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t s_tx_last_poll{0};                      // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static constexpr uint32_t TX_LOST_CB_FRAMES = 128;      // twice the 64 buffers the high performance setting uses
static constexpr uint32_t TX_LOST_CB_QUIET_FRAMES = 4;  // a quiet board: this many, for TX_LOST_CB_QUIET_MS
static constexpr uint32_t TX_LOST_CB_QUIET_MS = 60000;  // four times the longest stall measured on a working link

// TCP/IP thread, every frame the station sends. Counted before the call: the frame can finish before it returns.
static err_t counting_linkoutput(struct netif *netif, struct pbuf *p) {
  s_tx_accepted.fetch_add(1, std::memory_order_relaxed);
  const err_t err = s_sta_linkoutput(netif, p);
  if (err != ERR_OK)
    s_tx_accepted.fetch_sub(1, std::memory_order_relaxed);
  return err;
}

// Wi-Fi task, once per finished frame.
static void count_tx_done(uint8_t ifidx, uint8_t * /*data*/, uint16_t * /*data_len*/, bool /*ok*/) {
  if (ifidx == WIFI_IF_STA)
    s_tx_done.fetch_add(1, std::memory_order_release);
}

// done first (acquire): a frame accepted and finished between the two reads then shows as +1, never as -1.
static uint32_t tx_in_driver() {
  const uint32_t done = s_tx_done.load(std::memory_order_acquire);
  return s_tx_accepted.load(std::memory_order_relaxed) - done;
}

// Runs on the TCP/IP thread. Installing only when it is not ours already keeps the function from wrapping itself.
static esp_err_t swap_linkoutput(void *ctx) {
  auto *netif = static_cast<struct netif *>(ctx);
  if (netif->linkoutput != counting_linkoutput) {
    s_sta_linkoutput = netif->linkoutput;
    netif->linkoutput = counting_linkoutput;
  }
  return ESP_OK;
}

// Each Wi-Fi start adds the netif again, which sets linkoutput back, so this runs on every connect
static void install_tx_backlog_count() {
  auto *netif = static_cast<struct netif *>(esp_netif_get_netif_impl(s_sta_netif));
  s_tx_backlog_installed = esp_wifi_set_tx_done_cb(count_tx_done) == ESP_OK && netif != nullptr &&
                           esp_netif_tcpip_exec(swap_linkoutput, netif) == ESP_OK;
  if (!s_tx_backlog_installed) {
    ESP_LOGW(TAG, "Send backlog counter not installed");
    return;
  }
  s_tx_baseline = tx_in_driver();
  s_tx_done_seen = s_tx_done.load(std::memory_order_acquire);
  s_tx_accepted_seen = s_tx_accepted.load(std::memory_order_relaxed);
  s_tx_unfinished_since = s_tx_last_poll = App.get_loop_component_start_time();
}

// Finished frames stopped counting while new ones kept going in: something else took the TX-done callback
static bool tx_done_callback_lost() {
  const uint32_t done = s_tx_done.load(std::memory_order_acquire);
  const uint32_t accepted = s_tx_accepted.load(std::memory_order_relaxed);
  const uint32_t now = App.get_loop_component_start_time();
  // Polls far apart (BLE off) cannot tell when the new frames went in, so the wait starts over
  const bool gap = now - s_tx_last_poll >= TX_LOST_CB_QUIET_MS;
  s_tx_last_poll = now;
  // A refused frame is taken back, so the accepted count can also fall between polls
  if (done != s_tx_done_seen || static_cast<int32_t>(accepted - s_tx_accepted_seen) <= 0 || gap) {
    s_tx_done_seen = done;
    s_tx_accepted_seen = accepted;
    s_tx_unfinished_since = now;
    return false;
  }
  const uint32_t unfinished = accepted - s_tx_accepted_seen;
  return unfinished > TX_LOST_CB_FRAMES ||
         (unfinished >= TX_LOST_CB_QUIET_FRAMES && now - s_tx_unfinished_since >= TX_LOST_CB_QUIET_MS);
}

uint32_t WiFiComponent::get_tx_backlog() {
  if (!s_sta_connected || !s_tx_backlog_installed)
    return 0;
  if (tx_done_callback_lost()) {
    ESP_LOGW(TAG, "Send backlog counter stopped; off until the next connect");
    s_tx_backlog_installed = false;
    return 0;
  }
  const uint32_t in_driver = tx_in_driver();
  // Frames that bypass lwIP (EAPOL rekeys) and join frames finishing after the baseline only count as done
  if (static_cast<int32_t>(in_driver - s_tx_baseline) < 0)
    s_tx_baseline = in_driver;
  return in_driver - s_tx_baseline;
}
#endif

static ExpectedDisconnect s_expected_disconnect;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef USE_WIFI_DPP
/// Terminated copies of the received station credentials; the supplicant's wifi_config_t would grow every event

static void copy_terminated(char *dst, const uint8_t *src, size_t len) {
  memcpy(dst, src, len);
  dst[len] = '\0';
}
#endif

struct IDFWiFiEvent {
  esp_event_base_t event_base;
  int32_t event_id;
  union {
    wifi_event_sta_scan_done_t sta_scan_done;
    wifi_event_sta_connected_t sta_connected;
    wifi_event_sta_disconnected_t sta_disconnected;
    wifi_event_sta_authmode_change_t sta_authmode_change;
    wifi_event_ap_staconnected_t ap_staconnected;
    wifi_event_ap_stadisconnected_t ap_stadisconnected;
    wifi_event_ap_probe_req_rx_t ap_probe_req_rx;
    wifi_event_bss_rssi_low_t bss_rssi_low;
#ifdef USE_WIFI_DPP
    SavedWifiSettings *dpp_credentials;  // owned by the event; the rare 98 byte record does not widen the union
    wifi_event_dpp_failed_t dpp_failed;
#endif
    ip_event_got_ip_t ip_got_ip;
#if USE_NETWORK_IPV6
    ip_event_got_ip6_t ip_got_ip6;
#endif /* USE_NETWORK_IPV6 */
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    ip_event_assigned_ip_to_client_t ip_assigned_ip_to_client;
#else
    ip_event_ap_staipassigned_t ip_ap_staipassigned;
#endif
  } data;
};

// general design: event handler translates events and pushes them to a queue,
// events get processed in the main loop
void event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data) {
  IDFWiFiEvent event;
  memset(&event, 0, sizeof(IDFWiFiEvent));
  event.event_base = event_base;
  event.event_id = event_id;
  if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {  // NOLINT(bugprone-branch-clone)
    // no data
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_STOP) {  // NOLINT(bugprone-branch-clone)
    // no data
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_AUTHMODE_CHANGE) {
    memcpy(&event.data.sta_authmode_change, event_data, sizeof(wifi_event_sta_authmode_change_t));
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
    memcpy(&event.data.sta_connected, event_data, sizeof(wifi_event_sta_connected_t));
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
    memcpy(&event.data.sta_disconnected, event_data, sizeof(wifi_event_sta_disconnected_t));
  } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    memcpy(&event.data.ip_got_ip, event_data, sizeof(ip_event_got_ip_t));
#if USE_NETWORK_IPV6
  } else if (event_base == IP_EVENT && event_id == IP_EVENT_GOT_IP6) {
    memcpy(&event.data.ip_got_ip6, event_data, sizeof(ip_event_got_ip6_t));
#endif
#if defined(USE_WIFI_AP_WISP) && !defined(USE_WIFI_AP_WISP_STATIC_DNS)
  } else if (event_base == IP_EVENT &&
             (event_id == IP_EVENT_ETH_GOT_IP || event_id == IP_EVENT_PPP_GOT_IP)) {  // NOLINT(bugprone-branch-clone)
    // no data: the bridge rereads the resolvers an ethernet or modem upstream just received
#endif
  } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP) {  // NOLINT(bugprone-branch-clone)
    // no data
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
    memcpy(&event.data.sta_scan_done, event_data, sizeof(wifi_event_sta_scan_done_t));
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_START) {  // NOLINT(bugprone-branch-clone)
    // no data
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STOP) {  // NOLINT(bugprone-branch-clone)
    // no data
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_PROBEREQRECVED) {
    memcpy(&event.data.ap_probe_req_rx, event_data, sizeof(wifi_event_ap_probe_req_rx_t));
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
    memcpy(&event.data.ap_staconnected, event_data, sizeof(wifi_event_ap_staconnected_t));
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED) {
    memcpy(&event.data.ap_stadisconnected, event_data, sizeof(wifi_event_ap_stadisconnected_t));
#ifdef USE_WIFI_DPP
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_DPP_URI_READY) {
    // Kept on the component for the whole boot; the queued event only announces it
    const auto *uri = static_cast<const wifi_event_dpp_uri_ready_t *>(event_data);
    const size_t len = strnlen(uri->uri, uri->uri_data_len);
    auto copy = std::make_unique<char[]>(len + 1);
    copy_terminated(copy.get(), reinterpret_cast<const uint8_t *>(uri->uri), len);
    global_wifi_component->dpp_uri_ = std::move(copy);
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_DPP_CFG_RECVD) {
    const auto &sta = static_cast<const wifi_event_dpp_config_received_t *>(event_data)->wifi_cfg.sta;
    auto *credentials = new SavedWifiSettings;  // NOLINT(cppcoreguidelines-owning-memory)
    copy_terminated(credentials->ssid, sta.ssid, sizeof(sta.ssid));
    copy_terminated(credentials->password, sta.password, sizeof(sta.password));
    event.data.dpp_credentials = credentials;
  } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_DPP_FAILED) {
    memcpy(&event.data.dpp_failed, event_data, sizeof(wifi_event_dpp_failed_t));
#endif
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  } else if (event_base == IP_EVENT && event_id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
    memcpy(&event.data.ip_assigned_ip_to_client, event_data, sizeof(ip_event_assigned_ip_to_client_t));
#else
  } else if (event_base == IP_EVENT && event_id == IP_EVENT_AP_STAIPASSIGNED) {
    memcpy(&event.data.ip_ap_staipassigned, event_data, sizeof(ip_event_ap_staipassigned_t));
#endif
  } else {
    // did not match any event, don't send anything
    return;
  }

  // copy to heap — WiFi events are rare so heap alloc is fine
  auto *to_send = new IDFWiFiEvent;  // NOLINT(cppcoreguidelines-owning-memory)
  memcpy(to_send, &event, sizeof(IDFWiFiEvent));
  if (!global_wifi_component->event_queue_.push(to_send)) {
#ifdef USE_WIFI_DPP
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_DPP_CFG_RECVD)
      delete to_send->data.dpp_credentials;  // NOLINT(cppcoreguidelines-owning-memory)
#endif
    delete to_send;  // NOLINT(cppcoreguidelines-owning-memory)
  }
}

void WiFiComponent::wifi_pre_setup_() {
  // Network interface setup handled by network component
  s_wifi_event_group = xEventGroupCreate();
  if (s_wifi_event_group == nullptr) {
    ESP_LOGE(TAG, "xEventGroupCreate failed");
    return;
  }
  esp_event_handler_instance_t instance_wifi_id, instance_ip_id;
  esp_err_t err =
      esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, nullptr, &instance_wifi_id);
  if (err != ERR_OK) {
    ESP_LOGE(TAG, "esp_event_handler_instance_register failed: %s", esp_err_to_name(err));
    return;
  }
  err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, &event_handler, nullptr, &instance_ip_id);
  if (err != ERR_OK) {
    ESP_LOGE(TAG, "esp_event_handler_instance_register failed: %s", esp_err_to_name(err));
    return;
  }
  // NOTE: netif creation + esp_wifi_init() used to live here. They allocate ~15-30KB of
  // DMA-capable internal SRAM, which competes with W5500 SPI DMA and I2S DMA on
  // memory-tight devices. They are now deferred to wifi_lazy_init_(), called from
  // setup() when enable_on_boot_ is true, or from enable() on first runtime enable.
  // This makes enable_on_boot:false genuinely skip the wifi DMA allocation.
}

static wifi_init_config_t wifi_init_config() {
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (global_preferences->nvs_handle == 0) {
    ESP_LOGW(TAG, "starting wifi without nvs");
    cfg.nvs_enable = false;
  }
  return cfg;
}

void WiFiComponent::wifi_lazy_init_() {
  if (this->wifi_initialized_)
    return;

  // Guard each creation so partial init (e.g. a failed esp_wifi_init() below)
  // followed by a retry via enable() does not leak the existing netif handle
  // nor re-register the default WiFi handlers.
  if (s_sta_netif == nullptr)
    s_sta_netif = esp_netif_create_default_wifi_sta();
  if (s_sta_netif == nullptr) {
    // Allocation failed; leave wifi_initialized_ false so a later enable() retries.
    ESP_LOGE(TAG, "esp_netif_create_default_wifi_sta failed");
    return;
  }

#ifdef USE_WIFI_AP
  if (s_ap_netif == nullptr)
    s_ap_netif = esp_netif_create_default_wifi_ap();
#endif  // USE_WIFI_AP

  // The WiFi driver was started (e.g. by ESP-NOW with the wifi component disabled at
  // boot) before our STA netif existed. The default WIFI_EVENT_STA_START handler
  // therefore ran with no netif and never called esp_wifi_register_if_rxcb() -- the
  // only thing that points the driver's RX path at a netif (it sets
  // s_wifi_netifs[WIFI_IF_STA]). A bare esp_netif_action_start() would stop the
  // immediate crash (#17232) but leaves RX unbound, so the first association
  // associates at L2 yet never receives DHCP replies and times out (#17239). Restart
  // the driver now that the netif exists so STA_START re-runs the default handler and
  // wires RX correctly. ESP-NOW survives the stop/start (its peer state persists).
  // This also matches a self-retry: if esp_wifi_set_storage() below failed on a
  // previous wifi_lazy_init_() it returned without setting wifi_initialized_, and
  // esp_wifi_init() has since run, so esp_wifi_get_mode() now succeeds here too.
  wifi_mode_t mode;
  if (esp_wifi_get_mode(&mode) == ESP_OK) {
    ESP_LOGD(TAG, "WiFi driver already started without STA netif; restarting to bind it");
#ifdef USE_ESP32_HOSTED
    // esp_wifi_get_mode() asks the co-processor, whose Wi-Fi keeps running when only this chip restarts. The
    // host library refuses connect until this boot has called esp_wifi_init(); ESP-NOW or a self-retry already
    // did, and a second call returns ESP_ERR_INVALID_STATE.
    wifi_init_config_t cfg = wifi_init_config();
    esp_err_t init_err = esp_wifi_init(&cfg);
    if (init_err != ESP_OK && init_err != ESP_ERR_INVALID_STATE) {
      ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(init_err));
      return;
    }
#endif
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "esp_wifi_stop failed: %s", esp_err_to_name(err));
    }
    // Re-apply RAM storage; the normal init path does this, but it is skipped on
    // the self-retry case above, which would otherwise let the driver persist
    // credentials to NVS for the rest of the boot.
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "esp_wifi_set_storage failed: %s", esp_err_to_name(err));
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
      return;
    }
    s_wifi_started = true;
    this->wifi_initialized_ = true;
#ifdef USE_WIFI_DPP
    this->wifi_dpp_init_();
#endif
    return;
  }

  wifi_init_config_t cfg = wifi_init_config();
  esp_err_t err = esp_wifi_init(&cfg);
  if (err != ERR_OK) {
    ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
    return;
  }
  err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (err != ERR_OK) {
    ESP_LOGE(TAG, "esp_wifi_set_storage failed: %s", esp_err_to_name(err));
    return;
  }

  this->wifi_initialized_ = true;
#ifdef USE_WIFI_DPP
  this->wifi_dpp_init_();
#endif
}

#ifdef USE_WIFI_DPP
void WiFiComponent::wifi_dpp_init_() {
  // The supplicant needs a station interface; esp_wifi_init() leaves none when SoftAP is built in
  wifi_mode_t mode = WIFI_MODE_NULL;
  esp_wifi_get_mode(&mode);
  if (mode == WIFI_MODE_NULL || mode == WIFI_MODE_AP) {
    esp_err_t err = esp_wifi_set_mode(mode == WIFI_MODE_AP ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "%s failed: %s", LOG_STR_LITERAL("esp_wifi_set_mode"), esp_err_to_name(err));
      return;
    }
  }
  // With no callback the supplicant posts WIFI_EVENT_DPP_* events, handled with the other events
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  esp_err_t err = esp_supp_dpp_init();
#else
  esp_err_t err = esp_supp_dpp_init(nullptr);
#endif
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "%s failed: %s", LOG_STR_LITERAL("esp_supp_dpp_init"), esp_err_to_name(err));
    return;
  }
  err = esp_supp_dpp_bootstrap_gen(this->dpp_channels_, DPP_BOOTSTRAP_QR_CODE, this->dpp_key_, this->dpp_device_info_);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "%s failed: %s", LOG_STR_LITERAL("esp_supp_dpp_bootstrap_gen"), esp_err_to_name(err));
  }
}
#endif

bool WiFiComponent::wifi_mode_(optional<bool> sta, optional<bool> ap) {
  esp_err_t err;
  wifi_mode_t current_mode = WIFI_MODE_NULL;
  if (s_wifi_started) {
    err = esp_wifi_get_mode(&current_mode);
    if (err != ERR_OK) {
      ESP_LOGW(TAG, "esp_wifi_get_mode failed: %s", esp_err_to_name(err));
      return false;
    }
  }
  bool current_sta = current_mode == WIFI_MODE_STA || current_mode == WIFI_MODE_APSTA;
  bool current_ap = current_mode == WIFI_MODE_AP || current_mode == WIFI_MODE_APSTA;

  bool set_sta = sta.value_or(current_sta);
  bool set_ap = ap.value_or(current_ap);

  wifi_mode_t set_mode;
  if (set_sta && set_ap) {
    set_mode = WIFI_MODE_APSTA;
  } else if (set_sta && !set_ap) {
    set_mode = WIFI_MODE_STA;
  } else if (!set_sta && set_ap) {
    set_mode = WIFI_MODE_AP;
  } else {
    set_mode = WIFI_MODE_NULL;
  }

  if (current_mode == set_mode)
    return true;

  if (set_sta && !current_sta) {
    ESP_LOGV(TAG, "Enabling STA");
  } else if (!set_sta && current_sta) {
    ESP_LOGV(TAG, "Disabling STA");
  }
  if (set_ap && !current_ap) {
    ESP_LOGV(TAG, "Enabling AP");
  } else if (!set_ap && current_ap) {
    ESP_LOGV(TAG, "Disabling AP");
  }

  if (set_mode == WIFI_MODE_NULL && s_wifi_started) {
    err = esp_wifi_stop();
    if (err != ESP_OK) {
      ESP_LOGV(TAG, "esp_wifi_stop failed: %s", esp_err_to_name(err));
      return false;
    }
    s_wifi_started = false;
    return true;
  }

  err = esp_wifi_set_mode(set_mode);
  if (err != ERR_OK) {
    ESP_LOGW(TAG, "esp_wifi_set_mode failed: %s", esp_err_to_name(err));
    return false;
  }

#ifdef USE_WIFI_LONG_RANGE
  // Before the first esp_wifi_start() where possible; a later change misses the first connect attempt
  if (set_sta && !current_sta) {
    err = esp32_wifi::enable_long_range();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Enabling Long Range failed: %s", esp_err_to_name(err));
    }
  }
#endif

  if (set_mode != WIFI_MODE_NULL && !s_wifi_started) {
    err = esp_wifi_start();
    if (err != ESP_OK) {
      ESP_LOGV(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
      return false;
    }
    s_wifi_started = true;
  }

  return true;
}

bool WiFiComponent::wifi_sta_pre_setup_() { return this->wifi_mode_(true, {}); }

bool WiFiComponent::wifi_apply_output_power_(float output_power) {
  int8_t val = static_cast<int8_t>(output_power * 4);
  return esp_wifi_set_max_tx_power(val) == ESP_OK;
}

bool WiFiComponent::wifi_apply_power_save_() {
  wifi_ps_type_t power_save;
  switch (this->power_save_) {
    case WIFI_POWER_SAVE_LIGHT:
      power_save = WIFI_PS_MIN_MODEM;
      break;
    case WIFI_POWER_SAVE_HIGH:
      power_save = WIFI_PS_MAX_MODEM;
      break;
    case WIFI_POWER_SAVE_NONE:
    default:
      power_save = WIFI_PS_NONE;
      break;
  }
  bool success = esp_wifi_set_ps(power_save) == ESP_OK;
#ifdef USE_WIFI_POWER_SAVE_LISTENERS
  if (success)
    this->power_save_callbacks_.call(this->power_save_);
#endif
  return success;
}

#ifdef SOC_WIFI_SUPPORT_5G
bool WiFiComponent::wifi_apply_band_mode_() { return esp_wifi_set_band_mode(this->band_mode_) == ESP_OK; }

void WiFiComponent::set_band_mode(wifi_band_mode_t band_mode) {
  if (band_mode == this->band_mode_)
    return;
  this->band_mode_ = band_mode;
  // STA_START applies the band, so restart a running radio
  if (s_wifi_started) {
    this->disable();
    this->enable();
  }
}
#endif

bool WiFiComponent::wifi_sta_connect_(const WiFiAP &ap) {
  s_expected_disconnect.clear();
  // enable STA
  if (!this->wifi_mode_(true, {}))
    return false;
#ifdef USE_WIFI_DPP
  // A connect attempt ends the supplicant's listen; the next cooldown starts it again
  this->stop_dpp_listen_();
#endif

  // https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/network/esp_wifi.html#_CPPv417wifi_sta_config_t
  wifi_config_t conf;
  memset(&conf, 0, sizeof(conf));
  if (ap.ssid_.size() > sizeof(conf.sta.ssid)) {
    ESP_LOGE(TAG, "SSID too long");
    return false;
  }
  if (ap.password_.size() > sizeof(conf.sta.password)) {
    ESP_LOGE(TAG, "Password too long");
    return false;
  }
  memcpy(reinterpret_cast<char *>(conf.sta.ssid), ap.ssid_.c_str(), ap.ssid_.size());
  memcpy(reinterpret_cast<char *>(conf.sta.password), ap.password_.c_str(), ap.password_.size());

  // The weakest authmode to accept in the fast scan mode
  if (ap.password_.empty()) {
    conf.sta.threshold.authmode = WIFI_AUTH_OPEN;
  } else {
    // Set threshold based on configured minimum auth mode
    switch (this->min_auth_mode_) {
      case WIFI_MIN_AUTH_MODE_WPA:
        conf.sta.threshold.authmode = WIFI_AUTH_WPA_PSK;
        break;
      case WIFI_MIN_AUTH_MODE_WPA2:
        conf.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        break;
      case WIFI_MIN_AUTH_MODE_WPA3:
        conf.sta.threshold.authmode = WIFI_AUTH_WPA3_PSK;
        break;
    }
  }

#ifdef USE_WIFI_WPA2_EAP
  if (ap.get_eap().has_value()) {
    conf.sta.threshold.authmode = WIFI_AUTH_WPA2_ENTERPRISE;
  }
#endif

#ifdef USE_WIFI_11KV_SUPPORT
  conf.sta.btm_enabled = this->btm_;
  conf.sta.rm_enabled = this->rrm_;
#endif

  if (ap.has_bssid()) {
    conf.sta.bssid_set = true;
    memcpy(conf.sta.bssid, ap.get_bssid().data(), 6);
  } else {
    conf.sta.bssid_set = false;
  }
  if (ap.has_channel()) {
    conf.sta.channel = ap.get_channel();
    conf.sta.scan_method = WIFI_FAST_SCAN;
  } else {
    conf.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  }
  // Listen interval for ESP32 station to receive beacon when WIFI_PS_MAX_MODEM is set.
  // Units: AP beacon intervals. Defaults to 3 if set to 0.
  conf.sta.listen_interval = 0;

  // Protected Management Frame
  // Device will prefer to connect in PMF mode if other device also advertises PMF capability.
  conf.sta.pmf_cfg.capable = true;
  conf.sta.pmf_cfg.required = false;

  // note, we do our own filtering
  // The minimum rssi to accept in the fast scan mode
  conf.sta.threshold.rssi = -127;

  wifi_config_t current_conf;
  esp_err_t err;
  err = esp_wifi_get_config(WIFI_IF_STA, &current_conf);
  if (err != ERR_OK) {
    ESP_LOGW(TAG, "esp_wifi_get_config failed: %s", esp_err_to_name(err));
    // can continue
  }

  if (memcmp(&current_conf, &conf, sizeof(wifi_config_t)) != 0) {  // NOLINT
    // Events are handled in loop(), so expecting the leave after the disconnect is in time for it
    const bool disconnected = s_expected_disconnect.disconnect_and_expect_leave(
        [](uint8_t *bssid) {
          wifi_ap_record_t old_ap{};
          if (esp_wifi_sta_get_ap_info(&old_ap) != ESP_OK)
            return false;
          std::copy_n(old_ap.bssid, sizeof(old_ap.bssid), bssid);
          return true;
        },
        [&err]() {
          err = esp_wifi_disconnect();
          return err == ESP_OK;
        });
    if (!disconnected) {
      ESP_LOGV(TAG, "esp_wifi_disconnect failed: %s", esp_err_to_name(err));
      return false;
    }
    // The old session is gone even if configuring the next attempt fails.
    s_sta_connecting = false;
    this->clear_sta_session_();
  }

  err = esp_wifi_set_config(WIFI_IF_STA, &conf);
  if (err != ESP_OK) {
    ESP_LOGV(TAG, "esp_wifi_set_config failed: %s", esp_err_to_name(err));
    return false;
  }

#ifdef USE_WIFI_MANUAL_IP
  if (!this->wifi_sta_ip_config_(ap.get_manual_ip())) {
    return false;
  }
#else
  if (!this->wifi_sta_ip_config_({})) {
    return false;
  }
#endif

  // setup enterprise authentication if required
#ifdef USE_WIFI_WPA2_EAP
  const auto &eap_opt = ap.get_eap();
  if (eap_opt.has_value()) {
    // note: all certificates and keys have to be null terminated. Lengths are appended by +1 to include \0.
    const EAPAuth &eap = *eap_opt;
    err = esp_eap_client_set_identity((uint8_t *) eap.identity.c_str(), eap.identity.length());
    if (err != ESP_OK) {
      ESP_LOGV(TAG, "set_identity failed %d", err);
    }
    int ca_cert_len = strlen(eap.ca_cert);
    int client_cert_len = strlen(eap.client_cert);
    int client_key_len = strlen(eap.client_key);
    if (ca_cert_len) {
      err = esp_eap_client_set_ca_cert((uint8_t *) eap.ca_cert, ca_cert_len + 1);
      if (err != ESP_OK) {
        ESP_LOGV(TAG, "set_ca_cert failed %d", err);
      }
    }
    // workout what type of EAP this is
    // validation is not required as the config tool has already validated it
    if (client_cert_len && client_key_len) {
      // if we have certs, this must be EAP-TLS
      err = esp_eap_client_set_certificate_and_key((uint8_t *) eap.client_cert, client_cert_len + 1,
                                                   (uint8_t *) eap.client_key, client_key_len + 1,
                                                   (uint8_t *) eap.password.c_str(), eap.password.length());
      if (err != ESP_OK) {
        ESP_LOGV(TAG, "set_cert_key failed %d", err);
      }
    } else {
      // in the absence of certs, assume this is username/password based
      err = esp_eap_client_set_username((uint8_t *) eap.username.c_str(), eap.username.length());
      if (err != ESP_OK) {
        ESP_LOGV(TAG, "set_username failed %d", err);
      }
      err = esp_eap_client_set_password((uint8_t *) eap.password.c_str(), eap.password.length());
      if (err != ESP_OK) {
        ESP_LOGV(TAG, "set_password failed %d", err);
      }
      // set TTLS Phase 2, defaults to MSCHAPV2
      err = esp_eap_client_set_ttls_phase2_method(eap.ttls_phase_2);
      if (err != ESP_OK) {
        ESP_LOGV(TAG, "set_ttls_phase2_method failed %d", err);
      }
    }
    err = esp_wifi_sta_enterprise_enable();
    if (err != ESP_OK) {
      ESP_LOGV(TAG, "enterprise_enable failed %d", err);
    }
  }
#endif  // USE_WIFI_WPA2_EAP

  // Reset flags, do this _before_ wifi_station_connect as the callback method
  // may be called from wifi_station_connect
  s_sta_connecting = true;
  s_sta_connect_error = false;
  s_sta_connect_not_found = false;
  // Ensures we don't report connected before DHCP completes (IP_EVENT_STA_LOST_IP doesn't always fire on disconnect)
  this->clear_sta_session_();

  err = esp_wifi_connect();
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(err));
    // An expected leave no longer clears this, so the next attempt would wait for the connect timeout
    s_sta_connecting = false;
    return false;
  }

  return true;
}

void WiFiComponent::clear_sta_session_() {
  s_sta_connected = false;
  this->got_ipv4_address_ = false;
#if USE_NETWORK_IPV6 && (USE_NETWORK_MIN_IPV6_ADDR_COUNT > 0)
  this->num_ipv6_addresses_ = 0;
#endif
}

// sntp_servermode_dhcp() is an empty macro unless lwIP takes NTP servers from DHCP; that build needs the core lock
static void disable_dhcp_sntp() {
#if SNTP_GET_SERVERS_FROM_DHCP || SNTP_GET_SERVERS_FROM_DHCPV6
  LwIPLock lock;
#endif
  sntp_servermode_dhcp(false);
}

#if USE_NETWORK_IPV6 && (USE_NETWORK_MIN_IPV6_ADDR_COUNT > 0)
// How long after a driver roam SLAAC gets to settle before the IPv6 addresses are recounted.
static constexpr uint32_t IPV6_ROAM_SETTLE_MS = 5000;
#endif

#ifdef USE_WIFI_LEASE_CACHE
// Minimum lease time that must remain before a cached lease is applied.
static constexpr uint32_t LEASE_APPLY_MARGIN_SECS = 60;

// Seconds since capture on the RTC-domain clock; UINT32_MAX if the clock was reset (age unknown).
static uint32_t lease_cache_age_secs(const SavedWifiLeaseSettings &lease) {
  uint32_t now = static_cast<uint32_t>(esp_rtc_get_time_us() / 1000000ULL);
  return now >= lease.saved_at ? now - lease.saved_at : UINT32_MAX;
}

// Renewal deadline (T1) from capture; half the lease when T1 is missing or invalid (RFC 2131).
static uint32_t lease_renew_at_secs(const SavedWifiLeaseSettings &lease) {
  uint32_t renew_at = lease.t1_renew;
  if (renew_at == 0 || renew_at >= lease.lease_secs)
    renew_at = lease.lease_secs / 2;
  return renew_at;
}

// Starting the DHCP client drops the static address and DNS servers, so open connections reset
void WiFiComponent::renew_cached_lease_() {
  ESP_LOGI(TAG, "Cached lease renew deadline reached; re-acquiring the address over DHCP, connections may drop");
  this->applied_cached_lease_ = false;
  // Same SNTP leak guard as the DHCP path: https://github.com/esphome/issues/issues/2299
  disable_dhcp_sntp();
  esp_err_t err = esp_netif_dhcpc_start(s_sta_netif);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Lease renew: starting DHCP client failed: %s, retrying in 60 s", esp_err_to_name(err));
    this->set_timeout(LEASE_RENEW_TIMEOUT_ID, 60000, [this]() { this->renew_cached_lease_(); });
  }
}

bool WiFiComponent::lease_valid_for_apply_() const {
  const SavedWifiLeaseSettings &lease = this->cached_lease_;
  const WiFiAP *config = this->get_selected_sta_();
  if (lease.version != SAVED_WIFI_LEASE_VERSION || config == nullptr || lease.ap_index != this->selected_sta_index_ ||
      lease.ssid_hash != fnv1a_hash(config->get_ssid().c_str()))
    return false;
  // The age is only known when the RTC clock survived the reset (deep sleep or software reboot).
  esp_reset_reason_t reason = esp_reset_reason();
  if (reason != ESP_RST_DEEPSLEEP && reason != ESP_RST_SW)
    return false;
  uint32_t age = lease_cache_age_secs(lease);
  if (age == UINT32_MAX)
    return false;
  if (this->lease_cache_max_age_ != 0 && age > this->lease_cache_max_age_)
    return false;
  // Past T1 the lease needs DHCP renewal anyway.
  if (age >= lease_renew_at_secs(lease))
    return false;
  // Scale the margin with the lease: the RTC RC oscillator drifts a few percent.
  uint32_t margin = std::max<uint32_t>(LEASE_APPLY_MARGIN_SECS, lease.lease_secs / 16);
  return lease.lease_secs > age + margin;
}
#endif

bool WiFiComponent::wifi_sta_ip_config_(const optional<ManualIP> &manual_ip) {
  // enable STA
  if (!this->wifi_mode_(true, {}))
    return false;

  // Check if the STA interface is initialized before using it
  if (s_sta_netif == nullptr) {
    ESP_LOGW(TAG, "STA interface not initialized");
    return false;
  }

#if !USE_NETWORK_IPV4
  // No IPv4 stack: addresses come from SLAAC, validation rejects manual_ip
  (void) manual_ip;
  return true;
#else
  esp_netif_dhcp_status_t dhcp_status;
  esp_err_t err = esp_netif_dhcpc_get_status(s_sta_netif, &dhcp_status);
  if (err != ESP_OK) {
    ESP_LOGV(TAG, "esp_netif_dhcpc_get_status failed: %s", esp_err_to_name(err));
    return false;
  }

#ifdef USE_WIFI_LEASE_CACHE
  // Without a manual IP, a still-valid cached lease is applied as a static IP to skip DHCP.
  optional<ManualIP> effective_ip = manual_ip;
  this->applied_cached_lease_ = false;
  this->cancel_timeout(LEASE_RENEW_TIMEOUT_ID);
  if (!effective_ip.has_value() && this->lease_valid_for_apply_()) {
    const SavedWifiLeaseSettings &lease = this->cached_lease_;
    esp_ip4_addr_t ip4{lease.ip}, mask4{lease.netmask}, gw4{lease.gateway}, dns1_4{lease.dns1}, dns2_4{lease.dns2};
    ManualIP cached;
    cached.static_ip = network::IPAddress(&ip4);
    cached.gateway = network::IPAddress(&gw4);
    cached.subnet = network::IPAddress(&mask4);
    cached.dns1 = network::IPAddress(&dns1_4);
    cached.dns2 = network::IPAddress(&dns2_4);
    effective_ip = cached;
    this->applied_cached_lease_ = true;

    uint32_t age = lease_cache_age_secs(lease);
    uint32_t remaining = lease.lease_secs > age ? lease.lease_secs - age : 0;
    ESP_LOGI(TAG, "Applying cached lease " IPSTR ", ~%" PRIu32 "s left, skipping DHCP", IP2STR(&ip4), remaining);

    // Still awake at T1: switch to real DHCP. lease_valid_for_apply_() guarantees age < T1.
    uint32_t renew_in = lease_renew_at_secs(lease) - age;
    // Clamp below UINT32_MAX, which the scheduler treats as "don't run".
    uint32_t renew_ms =
        static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(renew_in) * 1000ULL, UINT32_MAX - 1));
    this->set_timeout(LEASE_RENEW_TIMEOUT_ID, renew_ms, [this]() { this->renew_cached_lease_(); });
  }
#else
  const optional<ManualIP> &effective_ip = manual_ip;
#endif

  if (!effective_ip.has_value()) {
    // lwIP starts the SNTP client if it gets an SNTP server from DHCP. We don't need the time, and more importantly,
    // the built-in SNTP client has a memory leak in certain situations. Disable this feature.
    // https://github.com/esphome/issues/issues/2299
    disable_dhcp_sntp();

    // No manual IP is set; use DHCP client
    if (dhcp_status != ESP_NETIF_DHCP_STARTED) {
      err = esp_netif_dhcpc_start(s_sta_netif);
      if (err != ESP_OK) {
        ESP_LOGV(TAG, "Starting DHCP client failed: %d", err);
      }
      return err == ESP_OK;
    }
    return true;
  }

  esp_netif_ip_info_t info;  // struct of ip4_addr_t with ip, netmask, gw
  info.ip = effective_ip->static_ip;
  info.gw = effective_ip->gateway;
  info.netmask = effective_ip->subnet;
  err = esp_netif_dhcpc_stop(s_sta_netif);
  if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
    ESP_LOGV(TAG, "Stopping DHCP client failed: %s", esp_err_to_name(err));
  }

  err = esp_netif_set_ip_info(s_sta_netif, &info);
  if (err != ESP_OK) {
    ESP_LOGV(TAG, "Setting manual IP info failed: %s", esp_err_to_name(err));
  }

  esp_netif_dns_info_t dns;
  if (effective_ip->dns1.is_set()) {
    dns.ip = effective_ip->dns1;
    esp_netif_set_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns);
  }
  if (effective_ip->dns2.is_set()) {
    dns.ip = effective_ip->dns2;
    esp_netif_set_dns_info(s_sta_netif, ESP_NETIF_DNS_BACKUP, &dns);
  }

  return true;
#endif  // USE_NETWORK_IPV4
}

#ifdef USE_WIFI_LEASE_CACHE
void WiFiComponent::save_lease_settings_() {
  // A cached lease applied as a static IP has no DHCP timing to capture.
  if (s_sta_netif == nullptr || this->applied_cached_lease_)
    return;

  const WiFiAP *config = this->get_selected_sta_();
  if (config == nullptr)
    return;
#ifdef USE_WIFI_MANUAL_IP
  if (config->has_manual_ip())
    return;
#endif

  esp_netif_ip_info_t info;
  if (esp_netif_get_ip_info(s_sta_netif, &info) != ESP_OK || info.ip.addr == 0)
    return;

  SavedWifiLeaseSettings lease{};
  lease.version = SAVED_WIFI_LEASE_VERSION;
  lease.ap_index = this->selected_sta_index_;
  lease.ssid_hash = fnv1a_hash(config->get_ssid().c_str());
  lease.ip = info.ip.addr;
  lease.netmask = info.netmask.addr;
  lease.gateway = info.gw.addr;

  esp_netif_dns_info_t dns;
  if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK && dns.ip.type == ESP_IPADDR_TYPE_V4) {
    lease.dns1 = dns.ip.u_addr.ip4.addr;
  }
  if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_BACKUP, &dns) == ESP_OK && dns.ip.type == ESP_IPADDR_TYPE_V4) {
    lease.dns2 = dns.ip.u_addr.ip4.addr;
  }

  // Lease timing is only in lwIP's internal DHCP state; without it the lease can't be aged.
  bool have_timing = false;
  if (auto *impl = static_cast<struct netif *>(esp_netif_get_netif_impl(s_sta_netif))) {
    LwIPLock lock;
    if (struct dhcp *d = netif_dhcp_data(impl)) {
      lease.lease_secs = d->offered_t0_lease;
      lease.t1_renew = d->offered_t1_renew;
      have_timing = true;
    }
  }
  if (!have_timing)
    return;

  lease.saved_at = static_cast<uint32_t>(esp_rtc_get_time_us() / 1000000ULL);

  // On flash, skip a write that would only bump saved_at (an older one only overstates the age),
  // unless it is from a previous RTC clock period (power cycle).
#ifdef USE_WIFI_LEASE_CACHE_IN_FLASH
  constexpr size_t compare_len = offsetof(SavedWifiLeaseSettings, saved_at);
#else
  constexpr size_t compare_len = sizeof(SavedWifiLeaseSettings);
#endif
  const SavedWifiLeaseSettings &previous = this->cached_lease_;
  if (previous.saved_at <= lease.saved_at && memcmp(&previous, &lease, compare_len) == 0)
    return;

  this->lease_cache_pref_.save(&lease);
  this->cached_lease_ = lease;

  ESP_LOGD(TAG, "Lease cache: saved " IPSTR " (network %d, lease %" PRIu32 "s)", IP2STR(&info.ip), lease.ap_index,
           lease.lease_secs);
}
#endif

esp_netif_t *WiFiComponent::get_esp_netif_sta() { return s_sta_netif; }

network::IPAddresses WiFiComponent::wifi_sta_ip_addresses() {
  if (!this->has_sta())
    return {};
  network::IPAddresses addresses;
#if USE_NETWORK_IPV4
  esp_netif_ip_info_t ip;
  esp_err_t err = esp_netif_get_ip_info(s_sta_netif, &ip);
  if (err != ESP_OK) {
    ESP_LOGV(TAG, "esp_netif_get_ip_info failed: %s", esp_err_to_name(err));
    // TODO: do something smarter
    // return false;
  } else {
    addresses[0] = network::IPAddress(&ip.ip);
  }
#endif
#if USE_NETWORK_IPV6
  network::fill_ip6_addresses(s_sta_netif, addresses);
#endif /* USE_NETWORK_IPV6 */
  return addresses;
}

bool WiFiComponent::wifi_apply_hostname_() {
  // setting is done in SYSTEM_EVENT_STA_START callback
  return true;
}
const char *get_auth_mode_str(uint8_t mode) {
  switch (mode) {
    case WIFI_AUTH_OPEN:
      return "OPEN";
    case WIFI_AUTH_WEP:
      return "WEP";
    case WIFI_AUTH_WPA_PSK:
      return "WPA PSK";
    case WIFI_AUTH_WPA2_PSK:
      return "WPA2 PSK";
    case WIFI_AUTH_WPA_WPA2_PSK:
      return "WPA/WPA2 PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE:
      return "WPA2 Enterprise";
    case WIFI_AUTH_WPA3_PSK:
      return "WPA3 PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK:
      return "WPA2/WPA3 PSK";
    case WIFI_AUTH_WAPI_PSK:
      return "WAPI PSK";
    default:
      return "UNKNOWN";
  }
}

const char *get_disconnect_reason_str(uint8_t reason) {
  switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
      return "Auth Expired";
    case WIFI_REASON_AUTH_LEAVE:
      return "Auth Leave";
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY:
      return "Disassociated Due to Inactivity";
#else
    case WIFI_REASON_ASSOC_EXPIRE:
      return "Association Expired";
#endif
    case WIFI_REASON_ASSOC_TOOMANY:
      return "Too Many Associations";
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    case WIFI_REASON_CLASS2_FRAME_FROM_NONAUTH_STA:
      return "Class 2 Frame from Non-Authenticated STA";
    case WIFI_REASON_CLASS3_FRAME_FROM_NONASSOC_STA:
      return "Class 3 Frame from Non-Associated STA";
#else
    case WIFI_REASON_NOT_AUTHED:
      return "Not Authenticated";
    case WIFI_REASON_NOT_ASSOCED:
      return "Not Associated";
#endif
    case WIFI_REASON_ASSOC_LEAVE:
      return "Association Leave";
    case WIFI_REASON_ASSOC_NOT_AUTHED:
      return "Association not Authenticated";
    case WIFI_REASON_DISASSOC_PWRCAP_BAD:
      return "Disassociate Power Cap Bad";
    case WIFI_REASON_DISASSOC_SUPCHAN_BAD:
      return "Disassociate Supported Channel Bad";
    case WIFI_REASON_IE_INVALID:
      return "IE Invalid";
    case WIFI_REASON_MIC_FAILURE:
      return "Mic Failure";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
      return "4-Way Handshake Timeout";
    case WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT:
      return "Group Key Update Timeout";
    case WIFI_REASON_IE_IN_4WAY_DIFFERS:
      return "IE In 4-Way Handshake Differs";
    case WIFI_REASON_GROUP_CIPHER_INVALID:
      return "Group Cipher Invalid";
    case WIFI_REASON_PAIRWISE_CIPHER_INVALID:
      return "Pairwise Cipher Invalid";
    case WIFI_REASON_AKMP_INVALID:
      return "AKMP Invalid";
    case WIFI_REASON_UNSUPP_RSN_IE_VERSION:
      return "Unsupported RSN IE version";
    case WIFI_REASON_INVALID_RSN_IE_CAP:
      return "Invalid RSN IE Cap";
    case WIFI_REASON_802_1X_AUTH_FAILED:
      return "802.1x Authentication Failed";
    case WIFI_REASON_CIPHER_SUITE_REJECTED:
      return "Cipher Suite Rejected";
    case WIFI_REASON_BEACON_TIMEOUT:
      return "Beacon Timeout";
    case WIFI_REASON_NO_AP_FOUND:
      return "AP Not Found";
    case WIFI_REASON_AUTH_FAIL:
      return "Authentication Failed";
    case WIFI_REASON_ASSOC_FAIL:
      return "Association Failed";
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
      return "Handshake Failed";
    case WIFI_REASON_CONNECTION_FAIL:
      return "Connection Failed";
    case WIFI_REASON_AP_TSF_RESET:
      return "AP TSF reset";
    case WIFI_REASON_ROAMING:
      return "Station Roaming";
    case WIFI_REASON_ASSOC_COMEBACK_TIME_TOO_LONG:
      return "Association comeback time too long";
    case WIFI_REASON_SA_QUERY_TIMEOUT:
      return "SA query timeout";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
      return "No AP found with compatible security";
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
      return "No AP found in auth mode threshold";
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      return "No AP found in RSSI threshold";
    case WIFI_REASON_UNSPECIFIED:
    default:
      return "Unspecified";
  }
}

#ifdef USE_WIFI_AP
// The driver's own station list cannot drift, so the count is read from it rather than kept by arithmetic
static void read_ap_clients(uint8_t &count) {
  wifi_sta_list_t sta_list;
  if (esp_wifi_ap_get_sta_list(&sta_list) == ESP_OK)
    count = sta_list.num;
}
#endif

bool WiFiComponent::wifi_loop_() {
  // Use pop() directly instead of empty() — pop() costs 1 memw (acquire on tail_),
  // while empty() costs 2 memw (acquire on both head_ and tail_) on Xtensa.
  IDFWiFiEvent *data = this->event_queue_.pop();
  if (data == nullptr)
    return false;

  do {
    wifi_process_event_(data);
    delete data;  // NOLINT(cppcoreguidelines-owning-memory)
  } while ((data = this->event_queue_.pop()) != nullptr);

  // Drops only occur when the queue is full, and only this loop drains it,
  // so if pop() returned nullptr above we can skip this check.
  uint16_t dropped = this->event_queue_.get_and_reset_dropped_count();
  if (dropped > 0) {
    ESP_LOGW(TAG, "Dropped %u WiFi events due to buffer overflow", dropped);
    // The previous AP's leave event may be among them, so it can no longer be told apart
    s_expected_disconnect.clear();
    s_scans_pending = 0;
#ifdef USE_WIFI_AP
    // A dropped join or leave is made up for by reading the list again
    if (this->ap_setup_)
      read_ap_clients(this->ap_clients_);
#endif
  }
  return true;
}
// Events are processed from queue in main loop context, but listener notifications
// must be deferred until after the state machine transitions (in check_connecting_finished)
// so that conditions like wifi.connected return correct values in automations.
void WiFiComponent::wifi_process_event_(IDFWiFiEvent *data) {
  esp_err_t err;
  if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_STA_START) {
    ESP_LOGV(TAG, "STA start");
    // apply hostname
    err = esp_netif_set_hostname(s_sta_netif, App.get_name().c_str());
    if (err != ERR_OK) {
      ESP_LOGW(TAG, "esp_netif_set_hostname failed: %s", esp_err_to_name(err));
    }

    // re-apply power save mode
    wifi_apply_power_save_();
#ifdef SOC_WIFI_SUPPORT_5G
    wifi_apply_band_mode_();
#endif

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_STA_STOP) {
    s_expected_disconnect.clear();
    ESP_LOGV(TAG, "STA stop");
    s_sta_connecting = false;

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_STA_AUTHMODE_CHANGE) {
    const auto &it = data->data.sta_authmode_change;
    ESP_LOGV(TAG, "Authmode Change old=%s new=%s", get_auth_mode_str(it.old_mode), get_auth_mode_str(it.new_mode));

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_STA_CONNECTED) {
    const auto &it = data->data.sta_connected;
    if (s_expected_disconnect.is_previous_ap(it.bssid)) {
      ESP_LOGD(TAG, "Ignoring queued connection from previous AP");
      return;
    }
    s_expected_disconnect.clear();
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    char bssid_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(it.bssid, bssid_buf);
    ESP_LOGV(TAG, "Connected ssid='%.*s' bssid=" LOG_SECRET("%s") " channel=%u, authmode=%s", it.ssid_len,
             (const char *) it.ssid, bssid_buf, it.channel, get_auth_mode_str(it.authmode));
#endif
    s_sta_connected = true;
#ifdef USE_WIFI_TX_BACKLOG
    install_tx_backlog_count();
#endif
#if USE_NETWORK_IPV6
    // Start SLAAC on association, not after a DHCPv4 lease that may never arrive.
    // Not esp_netif_create_ip6_linklocal(): it returns ESP_FAIL while the netif is down, and this queued event
    // can be handled before esp-netif's own STA_CONNECTED handler brings the netif up. lwIP accepts the
    // address on a down netif and starts DAD and router solicitation once it comes up.
    if (auto *netif = static_cast<struct netif *>(esp_netif_get_netif_impl(s_sta_netif)); netif != nullptr) {
      if (esp_err_t err = esp_netif_tcpip_exec(
              [](void *ctx) -> esp_err_t {
                auto *netif = static_cast<struct netif *>(ctx);
                netif_create_ip6_linklocal_address(netif, 1);
#if !USE_NETWORK_IPV4
                // Without DHCPv4, DNS servers come from RDNSS or stateless DHCPv6; esp_netif never starts the latter
                dhcp6_enable_stateless(netif);
#endif
                return ESP_OK;
              },
              netif);
          err != ESP_OK) {
        ESP_LOGW(TAG, "IPv6 link-local not created: %s", esp_err_to_name(err));
      } else {
        ESP_LOGD(TAG, "IPv6 link-local address created");
      }
    } else {
      ESP_LOGW(TAG, "No lwIP netif, IPv6 link-local not created");
    }
#endif /* USE_NETWORK_IPV6 */
    if (this->state_ == WIFI_COMPONENT_STATE_STA_CONNECTED) {
      // Driver-initiated roam: the WIFI_REASON_ROAMING disconnect was ignored,
      // so the state machine never left STA_CONNECTED.
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_INFO
      char roam_bssid_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
      format_mac_addr_upper(it.bssid, roam_bssid_s);
      ESP_LOGI(TAG, "Roamed ssid='%.*s' bssid=" LOG_SECRET("%s") " channel=%u", it.ssid_len, (const char *) it.ssid,
               roam_bssid_s, it.channel);
#endif
      bssid_t roam_bssid;
      std::copy(it.bssid, it.bssid + 6, roam_bssid.begin());
      this->handle_driver_roam_(roam_bssid, it.channel);
#if USE_NETWORK_IPV6 && (USE_NETWORK_MIN_IPV6_ADDR_COUNT > 0)
      // GOT_IP6 never counts down; once SLAAC settles drop addresses the new AP did not give back,
      // but never below the minimum, so a slow SLAAC does not read as a lost connection
      this->set_timeout(IPV6_RECOUNT_TIMEOUT_ID, IPV6_ROAM_SETTLE_MS, [this]() {
        if (!s_sta_connected)
          return;  // A disconnect already cleared the count
        esp_ip6_addr_t addresses[CONFIG_LWIP_IPV6_NUM_ADDRESSES];
        int count;
        {
          LwIPLock lock;
          count = esp_netif_get_all_ip6(s_sta_netif, addresses);
        }
        if (count < USE_NETWORK_MIN_IPV6_ADDR_COUNT || count == this->num_ipv6_addresses_)
          return;
        this->num_ipv6_addresses_ = static_cast<uint8_t>(count);
#ifdef USE_WIFI_IP_STATE_LISTENERS
        this->notify_ip_state_listeners_();
#endif
      });
#endif
    }
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
    // Defer listener notification until state machine reaches STA_CONNECTED
    // This ensures wifi.connected condition returns true in listener automations
    this->pending_.connect_state = true;
#endif
    // For static IP configurations (manual or cached lease), GOT_IP event may not fire, so notify IP listeners here
#if defined(USE_WIFI_IP_STATE_LISTENERS) && (defined(USE_WIFI_MANUAL_IP) || defined(USE_WIFI_LEASE_CACHE))
    bool static_ip = false;
#ifdef USE_WIFI_MANUAL_IP
    const WiFiAP *config = this->get_selected_sta_();
    static_ip = config && config->has_manual_ip();
#endif
#ifdef USE_WIFI_LEASE_CACHE
    static_ip = static_ip || this->applied_cached_lease_;
#endif
    if (static_ip) {
      this->notify_ip_state_listeners_();
    }
#endif

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_STA_DISCONNECTED) {
    const auto &it = data->data.sta_disconnected;
    if (it.reason == WIFI_REASON_ROAMING) {
      ESP_LOGI(TAG, "Disconnected ssid='%.*s' reason='Station Roaming'", it.ssid_len, (const char *) it.ssid);
      return;
    }
    const ExpectedLeave expected = s_expected_disconnect.consume_disconnect(
        it.bssid, it.reason == WIFI_REASON_ASSOC_LEAVE || it.reason == WIFI_REASON_STA_LEAVING ||
                      it.reason == WIFI_REASON_AUTH_LEAVE);
    const bool expected_disconnect = expected != ExpectedLeave::EXPECTED_LEAVE_NONE;
    if (expected_disconnect) {
      ESP_LOGD(TAG, "Expected leave of the previous %s",
               expected == ExpectedLeave::EXPECTED_LEAVE_AP ? LOG_STR_LITERAL("AP") : LOG_STR_LITERAL("attempt"));
    } else if (it.reason == WIFI_REASON_NO_AP_FOUND) {
      ESP_LOGW(TAG, "Disconnected ssid='%.*s' reason='Probe Request Unsuccessful'", it.ssid_len,
               (const char *) it.ssid);
      s_sta_connect_not_found = true;
    } else {
      char bssid_s[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
      format_mac_addr_upper(it.bssid, bssid_s);
      ESP_LOGW(TAG, "Disconnected ssid='%.*s' bssid=" LOG_SECRET("%s") " reason='%s'", it.ssid_len,
               (const char *) it.ssid, bssid_s, get_disconnect_reason_str(it.reason));
      s_sta_connect_error = true;
    }
    s_sta_connected = false;
    if (!expected_disconnect) {
      s_sta_connecting = false;
      this->error_from_callback_ = true;
    }
    // Refresh is_connected() cache; the old session is no longer connected.
    this->update_connected_state_();
#ifdef USE_WIFI_CONNECT_STATE_LISTENERS
    // An attempt that never associated ended no session listeners know of
    if (expected != ExpectedLeave::EXPECTED_LEAVE_ATTEMPT)
      this->notify_disconnect_state_listeners_();
#endif

#if defined(USE_WIFI_AP_WISP) && !defined(USE_WIFI_AP_WISP_STATIC_DNS)
  } else if (data->event_base == IP_EVENT &&
             (data->event_id == IP_EVENT_ETH_GOT_IP || data->event_id == IP_EVENT_PPP_GOT_IP)) {
    this->apply_ap_dns_();
#endif
#if USE_NETWORK_IPV4
  } else if (data->event_base == IP_EVENT && data->event_id == IP_EVENT_STA_GOT_IP) {
    const auto &it = data->data.ip_got_ip;
    esp_netif_ip_info_t current_ip{};
    if (!s_sta_connected || !esp_netif_is_netif_up(s_sta_netif) ||
        esp_netif_get_ip_info(s_sta_netif, &current_ip) != ESP_OK || current_ip.ip.addr != it.ip_info.ip.addr) {
      ESP_LOGV(TAG, "Ignoring stale IPv4 address event");
      return;
    }
    ESP_LOGV(TAG, "static_ip=" IPSTR " gateway=" IPSTR, IP2STR(&it.ip_info.ip), IP2STR(&it.ip_info.gw));
    this->got_ipv4_address_ = true;
#if defined(USE_WIFI_AP_WISP) && !defined(USE_WIFI_AP_WISP_STATIC_DNS)
    this->apply_ap_dns_();
#endif
#ifdef USE_WIFI_LEASE_CACHE
    this->save_lease_settings_();  // events are drained on the main loop
#endif
#ifdef USE_WIFI_IP_STATE_LISTENERS
    this->notify_ip_state_listeners_();
#endif
#endif  // USE_NETWORK_IPV4

#if USE_NETWORK_IPV6
  } else if (data->event_base == IP_EVENT && data->event_id == IP_EVENT_GOT_IP6) {
    const auto &it = data->data.ip_got_ip6;
    if (it.esp_netif != s_sta_netif) {
      return;  // another interface's address (AP netif, or ethernet alongside wifi)
    }
    if (!s_sta_connected) {
      ESP_LOGV(TAG, "Ignoring IPv6 address event before association");
      return;
    }
    ESP_LOGV(TAG, "IPv6 address=" IPV6STR, IPV62STR(it.ip6_info.ip));
#if USE_NETWORK_MIN_IPV6_ADDR_COUNT > 0
    // Count addresses, not events (a roam re-fires the link-local). Never count down while associated:
    // a roam briefly clears every address, which must not read as a lost connection.
    esp_ip6_addr_t addresses[CONFIG_LWIP_IPV6_NUM_ADDRESSES];
    uint8_t count;
    {
      LwIPLock lock;
      count = static_cast<uint8_t>(esp_netif_get_all_ip6(s_sta_netif, addresses));
    }
    this->num_ipv6_addresses_ = std::max(this->num_ipv6_addresses_, count);
#endif
#ifdef USE_WIFI_IP_STATE_LISTENERS
    this->notify_ip_state_listeners_();
#endif
#endif /* USE_NETWORK_IPV6 */

  } else if (data->event_base == IP_EVENT && data->event_id == IP_EVENT_STA_LOST_IP) {
    ESP_LOGV(TAG, "Lost IP");
    this->got_ipv4_address_ = false;

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_SCAN_DONE) {
    const auto &it = data->data.sta_scan_done;
    ESP_LOGV(TAG, "Scan done: status=%" PRIu32 " number=%u scan_id=%u", it.status, it.number, it.scan_id);
    // Only while connecting: a roaming scan has no timeout, so it must not wait for an event that was lost
    if (it.status != 0 && s_scans_pending > 1 && this->state_ == WIFI_COMPONENT_STATE_STA_SCANNING) {
      s_scans_pending--;
      return;  // a replaced scan; the new one is still running
    }
    s_scans_pending = 0;

    uint16_t number = it.number;
    const bool filtered = this->is_scan_driver_filtered_();
    const bool needs_full = this->needs_full_scan_results_();
    {
      // Mutate in place under the lock; blocking a portal request is fine and
      // avoids scratch buffers
      ScanResultsLock lock(this);
      this->scan_result_.clear();
      this->scan_done_ = true;
      if (it.status != 0) {
        // scan error
        return;
      }

      if (number == 0) {
        // no results
        return;
      }

      const size_t wanted = filtered ? std::min<size_t>(number, WIFI_SCAN_RESULT_BOUND) : number;
      // Storage is reused across the scans of one retry cycle and freed on connect; an exhausted
      // heap drops this scan and the retry logic scans again
      if (this->scan_result_.capacity() < wanted && !this->scan_result_.try_init(wanted)) {
        esp_wifi_clear_ap_list();
        ESP_LOGW(TAG, "No memory for %zu scan results", wanted);
        return;
      }

#ifdef USE_ESP32_HOSTED
      // getting records one at a time fails on P4 with hosted esp32 WiFi coprocessor
      // Presumably an upstream bug, work-around by getting all records at once
      // Use stack buffer (3904 bytes / ~80 bytes per record = ~48 records) with heap fallback
      static constexpr size_t SCAN_RECORD_STACK_COUNT = 3904 / sizeof(wifi_ap_record_t);
      SmallBufferWithHeapFallback<SCAN_RECORD_STACK_COUNT, wifi_ap_record_t> records(number);
      err = esp_wifi_scan_get_ap_records(&number, records.get());
      if (err != ESP_OK) {
        esp_wifi_clear_ap_list();
        ESP_LOGW(TAG, "esp_wifi_scan_get_ap_records failed: %s", esp_err_to_name(err));
        return;
      }
      for (uint16_t i = 0; i < number; i++) {
        wifi_ap_record_t &record = records.get()[i];
#else
      // Process one record at a time to avoid large buffer allocation
      for (uint16_t i = 0; i < number; i++) {
        wifi_ap_record_t record;
        err = esp_wifi_scan_get_ap_record(&record);
        if (err != ESP_OK) {
          ESP_LOGW(TAG, "esp_wifi_scan_get_ap_record failed: %s", esp_err_to_name(err));
          esp_wifi_clear_ap_list();  // Free remaining records not yet retrieved
          break;
        }
#endif  // USE_ESP32_HOSTED

        const char *ssid_cstr = reinterpret_cast<const char *>(record.ssid);
        if (!needs_full && !this->matches_configured_network_(ssid_cstr, record.bssid)) {
          this->log_discarded_scan_result_(ssid_cstr, record.bssid, record.rssi, record.primary);
          continue;
        }
        bssid_t bssid;
        std::copy(record.bssid, record.bssid + 6, bssid.begin());
        if (this->scan_result_.size() < wanted) {
          this->scan_result_.emplace_back(bssid, ssid_cstr, strlen(ssid_cstr), record.primary, record.rssi,
                                          record.authmode != WIFI_AUTH_OPEN, ssid_cstr[0] == '\0');
          continue;
        }
        // Records arrive in scan order, not by signal, so a bounded store keeps the strongest by
        // replacing its weakest entry. Only SSID and signal decide here; a channel or auth constrained
        // network hidden behind 12 stronger APs of its own SSID is not a real deployment
        WiFiScanResult *weakest = &this->scan_result_[0];
        for (auto &res : this->scan_result_) {
          if (res.get_rssi() < weakest->get_rssi())
            weakest = &res;
        }
        if (record.rssi <= weakest->get_rssi()) {
          this->log_discarded_scan_result_(ssid_cstr, record.bssid, record.rssi, record.primary);
          continue;
        }
        // Rebuilt in place rather than assigned; assignment pulls in CompactString's operators, 104 B of flash
        weakest->~WiFiScanResult();
        new (weakest) WiFiScanResult(bssid, ssid_cstr, strlen(ssid_cstr), record.primary, record.rssi,
                                     record.authmode != WIFI_AUTH_OPEN, ssid_cstr[0] == '\0');
      }
    }
    ESP_LOGV(TAG, "Scan complete: %u found, %zu stored%s", number, this->scan_result_.size(),
             filtered ? LOG_STR_LITERAL(" (driver filtered)") : LOG_STR_LITERAL(""));
#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
    this->notify_scan_results_listeners_();
#endif

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_AP_START) {
    ESP_LOGV(TAG, "AP start");
    this->ap_started_ = true;
#ifdef USE_WIFI_AP_WISP
    // NAPT needs the interface up, so it cannot be part of the setup. Without it the clients have no way out, so
    // the AP goes down and its setup runs again, which brings it back up through this event.
    if (esp_err_t err = esp_netif_napt_enable(s_ap_netif); err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to enable NAT: %s", esp_err_to_name(err));
      this->disable_ap_();
    }
#endif

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_AP_STOP) {
    ESP_LOGV(TAG, "AP stop");
    this->ap_started_ = false;

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_AP_PROBEREQRECVED) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
    const auto &it = data->data.ap_probe_req_rx;
    char mac_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(it.mac, mac_buf);
    ESP_LOGVV(TAG, "AP receive Probe Request MAC=%s RSSI=%d", mac_buf, it.rssi);
#endif

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_AP_STACONNECTED) {
#ifdef USE_WIFI_AP
    read_ap_clients(this->ap_clients_);
#endif
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    const auto &it = data->data.ap_staconnected;
    char mac_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(it.mac, mac_buf);
    ESP_LOGV(TAG, "AP client connected MAC=%s", mac_buf);
#endif

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_AP_STADISCONNECTED) {
#ifdef USE_WIFI_AP
    read_ap_clients(this->ap_clients_);
#endif
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    const auto &it = data->data.ap_stadisconnected;
    char mac_buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    format_mac_addr_upper(it.mac, mac_buf);
    ESP_LOGV(TAG, "AP client disconnected MAC=%s", mac_buf);
#endif

#ifdef USE_WIFI_DPP
  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_DPP_URI_READY) {
    ESP_LOGD(TAG, "DPP URI: %s", this->dpp_uri_.get());
#ifdef USE_WIFI_DPP_URI_TRIGGER
    this->dpp_uri_callback_.call(this->dpp_uri_.get());
#endif

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_DPP_CFG_RECVD) {
    const std::unique_ptr<SavedWifiSettings> credentials(data->data.dpp_credentials);
    this->dpp_listening_ = false;
    ESP_LOGI(TAG, "DPP configured network " LOG_SECRET("'%s'"), credentials->ssid);
    // The reboot timer starts over for the connect attempt, as after a boot with saved credentials
    this->set_last_connected_(App.get_loop_component_start_time());
    // Saved like portal credentials; from a cooldown this already restarts the retries
    this->save_wifi_sta(credentials->ssid, credentials->password);
    if (this->state_ == WIFI_COMPONENT_STATE_OFF || this->state_ == WIFI_COMPONENT_STATE_AP) {
      // Without networks the station machine was never started; an AP without a portal sits in AP
      this->start_connecting(*this->get_selected_sta_());
    }

  } else if (data->event_base == WIFI_EVENT && data->event_id == WIFI_EVENT_DPP_FAILED) {
    this->dpp_listening_ = false;
    ESP_LOGW(TAG, "DPP failed: %s", esp_err_to_name(data->data.dpp_failed.failure_reason));
#endif  // USE_WIFI_DPP

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  } else if (data->event_base == IP_EVENT && data->event_id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
    const auto &it = data->data.ip_assigned_ip_to_client;
#else
  } else if (data->event_base == IP_EVENT && data->event_id == IP_EVENT_AP_STAIPASSIGNED) {
    const auto &it = data->data.ip_ap_staipassigned;
#endif
    ESP_LOGV(TAG, "AP client assigned IP " IPSTR, IP2STR(&it.ip));
  }
}

WiFiSTAConnectStatus WiFiComponent::wifi_sta_connect_status_() const {
  if (s_sta_connected && (!USE_NETWORK_IPV4 || this->got_ipv4_address_)) {
#if USE_NETWORK_IPV6 && (USE_NETWORK_MIN_IPV6_ADDR_COUNT > 0)
    if (this->num_ipv6_addresses_ >= USE_NETWORK_MIN_IPV6_ADDR_COUNT) {
      return WiFiSTAConnectStatus::CONNECTED;
    }
#else
    return WiFiSTAConnectStatus::CONNECTED;
#endif /* USE_NETWORK_IPV6 */
  }
  if (s_sta_connect_error) {
    return WiFiSTAConnectStatus::ERROR_CONNECT_FAILED;
  }
  if (s_sta_connect_not_found) {
    return WiFiSTAConnectStatus::ERROR_NETWORK_NOT_FOUND;
  }
  if (s_sta_connecting) {
    return WiFiSTAConnectStatus::CONNECTING;
  }
  return WiFiSTAConnectStatus::IDLE;
}
bool WiFiComponent::wifi_scan_start_(bool passive) {
  // enable STA
  if (!this->wifi_mode_(true, {}))
    return false;

  wifi_scan_config_t config{};
  config.ssid = reinterpret_cast<uint8_t *>(const_cast<char *>(this->scan_driver_filter_()));
  config.bssid = nullptr;
  config.channel = 0;
  config.show_hidden = true;
  config.scan_type = passive ? WIFI_SCAN_TYPE_PASSIVE : WIFI_SCAN_TYPE_ACTIVE;
  if (passive) {
    config.scan_time.passive = 300;
  } else {
    config.scan_time.active.min = 100;
    config.scan_time.active.max = 300;
  }
  // When scanning while connected (roaming), return to home channel between
  // each scanned channel to maintain the connection (helps with BLE/WiFi coexistence)
#ifdef CONFIG_SOC_WIFI_SUPPORTED
  if (this->is_roaming_scan_active()) {
    config.coex_background_scan = true;
  }
#endif

  esp_err_t err = esp_wifi_scan_start(&config, false);
  if (err != ESP_OK) {
    ESP_LOGV(TAG, "esp_wifi_scan_start failed: %s", esp_err_to_name(err));
    return false;
  }

  this->scan_driver_filtered_ = config.ssid != nullptr;
  s_scans_pending++;
  this->scan_done_ = false;
  return true;
}

#ifdef USE_WIFI_AP
bool WiFiComponent::wifi_ap_ip_config_(const optional<ManualIP> &manual_ip) {
  esp_err_t err;

  // Check if the AP interface is initialized before using it
  if (s_ap_netif == nullptr) {
    ESP_LOGW(TAG, "AP interface not initialized");
    return false;
  }

  esp_netif_ip_info_t info;
  if (manual_ip.has_value()) {
    info.ip = manual_ip->static_ip;
    info.gw = manual_ip->gateway;
    info.netmask = manual_ip->subnet;
  } else {
    info.ip = network::IPAddress(192, 168, 4, 1);
    info.gw = network::IPAddress(192, 168, 4, 1);
    info.netmask = network::IPAddress(255, 255, 255, 0);
  }

  err = esp_netif_dhcps_stop(s_ap_netif);
  if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
    ESP_LOGE(TAG, "esp_netif_dhcps_stop failed: %s", esp_err_to_name(err));
    return false;
  }

  err = esp_netif_set_ip_info(s_ap_netif, &info);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_netif_set_ip_info failed: %d", err);
    return false;
  }

  dhcps_lease_t lease;
  lease.enable = true;
  network::IPAddress start_address = network::IPAddress(&info.ip);
  start_address += 99;
  lease.start_ip = start_address;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
#endif
  ESP_LOGV(TAG, "DHCP server IP lease start: %s", start_address.str_to(ip_buf));
  start_address += 10;
  lease.end_ip = start_address;
  ESP_LOGV(TAG, "DHCP server IP lease end: %s", start_address.str_to(ip_buf));
  err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_REQUESTED_IP_ADDRESS, &lease, sizeof(lease));

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_netif_dhcps_option failed: %d", err);
    return false;
  }

#if defined(USE_CAPTIVE_PORTAL) || defined(USE_WEBSERVER_CAPTIVE)
  // DHCP option 114 (captive portal URI) lets clients find the portal; either define means one exists
  // Buffer must be static - dhcps_set_option_info stores pointer, doesn't copy
  static char captive_portal_uri[24];        // "http://" (7) + IPv4 max (15) + null
  memcpy(captive_portal_uri, "http://", 7);  // NOLINT(bugprone-not-null-terminated-result) - str_to null-terminates
  network::IPAddress(&info.ip).str_to(captive_portal_uri + 7);
  err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, captive_portal_uri,
                               strlen(captive_portal_uri));
  if (err != ESP_OK) {
    ESP_LOGV(TAG, "Failed to set DHCP captive portal URI: %s", esp_err_to_name(err));
  } else {
    ESP_LOGV(TAG, "DHCP Captive Portal URI set to: %s", captive_portal_uri);
  }
#endif

#ifdef USE_WIFI_AP_WISP
  // Offer resolvers through DHCP: the configured ones, otherwise the station's (with a portal, the AP's own
  // address while there is none). A failure fails the setup and it is tried again.
  uint8_t dns_offer = 1;
  err =
      esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &dns_offer, sizeof(dns_offer));
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to enable DHCP DNS option: %s", esp_err_to_name(err));
  }
  if (err != ESP_OK || !this->write_ap_dns_())
    return false;
#endif

  err = esp_netif_dhcps_start(s_ap_netif);
  // Before the access point is up, its start event brings the server up with these settings
  if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_IF_NOT_READY) {
    ESP_LOGE(TAG, "esp_netif_dhcps_start failed: %d", err);
    return false;
  }

  return true;
}

bool WiFiComponent::wifi_start_ap_(const WiFiAP &ap) {
  // The address and DHCP settings go in before the access point starts: its start event starts the DHCP
  // server on the event task, and settings written after that race it.
#ifdef USE_WIFI_MANUAL_IP
  if (!this->wifi_ap_ip_config_(ap.get_manual_ip())) {
#else
  if (!this->wifi_ap_ip_config_({})) {
#endif
    ESP_LOGE(TAG, "wifi_ap_ip_config_ failed:");
    return false;
  }

  // enable AP
  if (!this->wifi_mode_({}, true))
    return false;

  wifi_config_t conf;
  memset(&conf, 0, sizeof(conf));
  if (ap.ssid_.size() > sizeof(conf.ap.ssid)) {
    ESP_LOGE(TAG, "AP SSID too long");
    return false;
  }
  memcpy(reinterpret_cast<char *>(conf.ap.ssid), ap.ssid_.c_str(), ap.ssid_.size());
  conf.ap.channel = ap.has_channel() ? ap.get_channel() : 1;
#ifdef SOC_WIFI_SUPPORT_5G
  // Configured channels are 2.4 GHz (1-14); 5 GHz only mode needs a 5 GHz channel
  static constexpr uint8_t AP_CHANNEL_5G = 36;
  if (this->band_mode_ == WIFI_BAND_MODE_5G_ONLY) {
    if (ap.has_channel()) {
      ESP_LOGW(TAG, "AP channel %u is not available in 5 GHz only mode, using %u", ap.get_channel(), AP_CHANNEL_5G);
    }
    conf.ap.channel = AP_CHANNEL_5G;
  }
#endif
  conf.ap.ssid_hidden = ap.get_hidden();
  conf.ap.max_connection = 5;
  conf.ap.beacon_interval = 100;

  if (ap.password_.empty()) {
    conf.ap.authmode = WIFI_AUTH_OPEN;
    *conf.ap.password = 0;
  } else {
    conf.ap.authmode = WIFI_AUTH_WPA2_PSK;
    if (ap.password_.size() > sizeof(conf.ap.password)) {
      ESP_LOGE(TAG, "AP password too long");
      return false;
    }
    memcpy(reinterpret_cast<char *>(conf.ap.password), ap.password_.c_str(), ap.password_.size());
  }

  // pairwise cipher of SoftAP, group cipher will be derived using this.
  conf.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;

  esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &conf);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_wifi_set_config failed: %d", err);
    return false;
  }
  return true;
}

network::IPAddress WiFiComponent::wifi_soft_ap_ip() {
  esp_netif_ip_info_t ip;
  esp_netif_get_ip_info(s_ap_netif, &ip);
  return network::IPAddress(&ip.ip);
}
#endif  // USE_WIFI_AP

#ifdef USE_WIFI_DPP
bool WiFiComponent::wifi_dpp_start_listen_() {
  esp_err_t err = esp_supp_dpp_start_listen();
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "%s failed: %s", LOG_STR_LITERAL("esp_supp_dpp_start_listen"), esp_err_to_name(err));
    return false;
  }
  ESP_LOGD(TAG, "DPP listening for a configurator");
  return true;
}

void WiFiComponent::wifi_dpp_stop_listen_() { esp_supp_dpp_stop_listen(); }
#endif

void WiFiComponent::on_powerdown() {
  // Leave the AP before esp_restart() or deep sleep stops Wi-Fi. esp_wifi_stop() while associated
  // makes the ESP32 retransmit its Disassociation up to the retry limit although the AP ACKs it
  // (32 copies with protected management frames), which some APs handle badly.
  // Upstream bug: https://github.com/espressif/esp-idf/issues/19443 - remove this once it is fixed
  // in the ESP-IDF versions we support.
  // Ask the driver: s_sta_connected lags until the main loop has handled the connect event.
  wifi_ap_record_t ap_info;
  if (esp_wifi_sta_get_ap_info(&ap_info) != ESP_OK)
    return;
  ESP_LOGD(TAG, "Disconnecting before powerdown");
  esp_wifi_disconnect();
  delay(100);  // NOLINT: once per reboot or deep sleep, lets the disassociation go out
}

bool WiFiComponent::wifi_disconnect_() { return esp_wifi_disconnect(); }

bssid_t WiFiComponent::wifi_bssid() {
  bssid_t bssid{};
  wifi_ap_record_t info;
  esp_err_t err = esp_wifi_sta_get_ap_info(&info);
  if (err != ESP_OK) {
    // Very verbose only: this is expected during dump_config() before connection is established (PR #9823)
    ESP_LOGVV(TAG, "esp_wifi_sta_get_ap_info failed: %s", esp_err_to_name(err));
    return bssid;
  }
  std::copy(info.bssid, info.bssid + 6, bssid.begin());
  return bssid;
}
const char *WiFiComponent::wifi_ssid_to(std::span<char, SSID_BUFFER_SIZE> buffer) {
  wifi_ap_record_t info{};
  esp_err_t err = esp_wifi_sta_get_ap_info(&info);
  if (err != ESP_OK) {
    buffer[0] = '\0';
    return buffer.data();
  }
  // info.ssid is uint8[33], but only 32 bytes are SSID data
  size_t len = strnlen(reinterpret_cast<const char *>(info.ssid), 32);
  memcpy(buffer.data(), info.ssid, len);
  buffer[len] = '\0';
  return buffer.data();
}
int8_t WiFiComponent::wifi_rssi() {
  wifi_ap_record_t info;
  esp_err_t err = esp_wifi_sta_get_ap_info(&info);
  if (err != ESP_OK) {
    // Very verbose only: this is expected during dump_config() before connection is established (PR #9823)
    ESP_LOGVV(TAG, "esp_wifi_sta_get_ap_info failed: %s", esp_err_to_name(err));
    return WIFI_RSSI_DISCONNECTED;
  }
  return info.rssi;
}
int32_t WiFiComponent::get_wifi_channel() {
  uint8_t primary;
  wifi_second_chan_t second;
  esp_err_t err = esp_wifi_get_channel(&primary, &second);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_wifi_get_channel failed: %s", esp_err_to_name(err));
    return 0;
  }
  return primary;
}
network::IPAddress WiFiComponent::wifi_subnet_mask_() {
#if USE_NETWORK_IPV4
  esp_netif_ip_info_t ip;
  esp_err_t err = esp_netif_get_ip_info(s_sta_netif, &ip);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_netif_get_ip_info failed: %s", esp_err_to_name(err));
    return {};
  }
  return network::IPAddress(&ip.netmask);
#else
  return {};
#endif
}
network::IPAddress WiFiComponent::wifi_gateway_ip_() {
#if USE_NETWORK_IPV4
  esp_netif_ip_info_t ip;
  esp_err_t err = esp_netif_get_ip_info(s_sta_netif, &ip);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_netif_get_ip_info failed: %s", esp_err_to_name(err));
    return {};
  }
  return network::IPAddress(&ip.gw);
#else
  return {};
#endif
}
network::IPAddress WiFiComponent::wifi_dns_ip_(int num) {
  const ip_addr_t *dns_ip = dns_getserver(num);
  return network::IPAddress(dns_ip);
}

#ifdef USE_WIFI_AP_WISP
// A DHCP server interface takes a backup resolver from ESP-IDF 6.0
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
static constexpr size_t AP_DNS_COUNT = 2;
#else
static constexpr size_t AP_DNS_COUNT = 1;
#endif
#ifdef USE_WIFI_AP_WISP_STATIC_DNS
// The configured resolvers as lwIP stores them, from codegen
static constexpr uint32_t AP_DNS[] = {
    WIFI_AP_WISP_DNS_0,
#ifdef WIFI_AP_WISP_DNS_1
    WIFI_AP_WISP_DNS_1,
#endif
};
#endif

static uint32_t upstream_dns(size_t i) {
#ifdef USE_WIFI_AP_WISP_STATIC_DNS
  return i < std::size(AP_DNS) ? AP_DNS[i] : 0;
#else
  return ip_addr_get_ip4_u32(dns_getserver(i));
#endif
}

static uint32_t ap_dns_to_offer(size_t i, [[maybe_unused]] bool own) {
#ifdef USE_WIFI_AP_WISP_PORTAL
  if (own) {
    esp_netif_ip_info_t ip{};
    if (s_ap_netif != nullptr && esp_netif_get_ip_info(s_ap_netif, &ip) == ESP_OK)
      return ip.ip.addr;
    ESP_LOGW(TAG, "Failed to read the AP address to offer as resolver");
    return 0;
  }
  // A slot the upstream leaves empty repeats the primary, so the AP's own address is replaced there too
  const uint32_t addr = upstream_dns(i);
  return addr != 0 ? addr : upstream_dns(0);
#else
  return upstream_dns(i);
#endif
}

bool WiFiComponent::ap_dns_known_() { return upstream_dns(0) != 0; }

#ifdef USE_WIFI_AP_WISP_PORTAL
bool WiFiComponent::offer_own_dns_() {
  return !this->ap_dns_known_() || (this->has_sta() && this->is_ap_portal_active_());
}
#endif

bool WiFiComponent::write_ap_dns_() {
#ifdef USE_WIFI_AP_WISP_PORTAL
  const bool own = this->offer_own_dns_();
  this->ap_offers_own_dns_ = own;
#else
  const bool own = false;
#endif
  bool ok = true;
  for (size_t i = 0; i < AP_DNS_COUNT; i++) {
    const uint32_t addr = ap_dns_to_offer(i, own);
    if (addr == 0) {
      ok = ok && !own;  // the AP's own address could not be read
      continue;
    }
    esp_netif_dns_info_t info{};
    info.ip.type = ESP_IPADDR_TYPE_V4;
    info.ip.u_addr.ip4.addr = addr;
    esp_err_t err = esp_netif_set_dns_info(s_ap_netif, static_cast<esp_netif_dns_type_t>(i), &info);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Failed to set DHCP DNS server %u: %s", (unsigned) i, esp_err_to_name(err));
      ok = false;
    } else {
      ESP_LOGV(TAG, "DHCP DNS server: " IPSTR, IP2STR(&info.ip.u_addr.ip4));
    }
  }
  return ok;
}

#ifndef USE_WIFI_AP_WISP_STATIC_DNS
void WiFiComponent::apply_ap_dns_() {
  if (!this->ap_setup_)
    return;  // loop() brings the AP up, and its setup writes the resolvers
  // The DHCP server holds what it offers, so there is nothing to cache; a failed update is noticed again with the
  // next lease. A resolver the station lost stays offered (set_dns_info rejects an empty address), or with a
  // portal gives way to the AP's own address.
#ifdef USE_WIFI_AP_WISP_PORTAL
  const bool own = this->offer_own_dns_();
#else
  const bool own = false;
#endif
  bool changed = false;
  for (size_t i = 0; i < AP_DNS_COUNT && !changed; i++) {
    const uint32_t addr = ap_dns_to_offer(i, own);
    esp_netif_dns_info_t current{};
    // A missing own address goes through the setup too, which then fails and restarts the AP
    changed =
        (addr == 0 && own) ||
        (addr != 0 && (esp_netif_get_dns_info(s_ap_netif, static_cast<esp_netif_dns_type_t>(i), &current) != ESP_OK ||
                       current.ip.u_addr.ip4.addr != addr));
  }
  if (!changed)
    return;
#ifdef USE_WIFI_AP_WISP_PORTAL
  // Clients rejoin whenever the offer switches between the AP's own address and the upstream's resolver
  const bool offered_own = this->ap_offers_own_dns_;
#endif
  // The IP setup programs the DHCP server from scratch without touching the soft AP, so clients stay joined
#ifdef USE_WIFI_MANUAL_IP
  const bool ok = this->wifi_ap_ip_config_(this->ap_.get_manual_ip());
#else
  const bool ok = this->wifi_ap_ip_config_({});
#endif
  if (!ok) {
    this->disable_ap_();
    return;
  }
#ifdef USE_WIFI_AP_WISP_PORTAL
  if (offered_own != this->ap_offers_own_dns_)
    this->drop_ap_clients_();
#endif
}

#ifdef USE_WIFI_AP_WISP_PORTAL
void WiFiComponent::drop_ap_clients_(uint8_t attempt) {
  static constexpr uint8_t MAX_ATTEMPTS = 5;
  if (!this->ap_setup_)
    return;
  esp_err_t err = esp_wifi_deauth_sta(0);
  if (err == ESP_OK)
    return;
  if (attempt + 1 >= MAX_ATTEMPTS) {
    ESP_LOGW(TAG, "Failed to drop AP clients so they pick up the new resolver: %s; restarting AP",
             esp_err_to_name(err));
    this->disable_ap_();  // loop() starts it again, and the clients rejoin
    return;
  }
  ESP_LOGW(TAG, "Failed to drop AP clients so they pick up the new resolver: %s; retrying", esp_err_to_name(err));
  this->set_timeout(AP_DEAUTH_RETRY_TIMEOUT_ID, 1000, [this, attempt]() { this->drop_ap_clients_(attempt + 1); });
}
#endif
#endif  // USE_WIFI_AP_WISP_STATIC_DNS
#endif  // USE_WIFI_AP_WISP

}  // namespace esphome::wifi
#endif  // USE_ESP32
#endif
