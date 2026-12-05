#include "network_component.h"

#include "esphome/core/defines.h"
#if defined(USE_NETWORK) && defined(USE_ESP32)
#include "esphome/core/log.h"
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "lwip/opt.h"

#ifdef USE_NETWORK_DEFAULT_ROUTE
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esp_netif_net_stack.h"
#include "lwip/dns.h"
#include "lwip/netif.h"
#include "ip_address.h"
#include "uplink_health.h"
#include "util.h"
#include <array>
#endif

namespace esphome::network {

ESPHOME_LOG_TAG(TAG, "network");

#ifdef USE_NETWORK_DEFAULT_ROUTE
NetworkComponent *global_network_component = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

NetworkComponent::NetworkComponent() { global_network_component = this; }
#endif

void NetworkComponent::setup() {
  // Initialize ESP-IDF network interfaces and ensure the default event loop exists
  esp_err_t err;
  err = esp_netif_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_netif_init failed: (%d) %s", err, esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  err = esp_event_loop_create_default();
  // ESP_ERR_INVALID_STATE is returned if the default loop already exists,
  // which is fine since we just want to make sure it exists
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "esp_event_loop_create_default failed: (%d) %s", err, esp_err_to_name(err));
    this->mark_failed();
    return;
  }
}

void NetworkComponent::dump_config() {
  // The effective compile-time lwIP value, so the log reflects tcp_send_buffer
  // or the high performance bundle when either changed it.
  ESP_LOGCONFIG(TAG,
                "Network:\n"
                "  TCP send buffer: %d bytes",
                TCP_SND_BUF);
#ifdef USE_NETWORK_UPLINK_CHECK
  this->uplink_check_.dump_config();
#endif
}

#ifdef USE_NETWORK_DEFAULT_ROUTE
#ifdef USE_ETHERNET
static esp_netif_t *netif_of(ethernet::EthernetComponent &ethernet) { return ethernet.get_esp_netif(); }
#endif
#ifdef USE_MODEM
static esp_netif_t *netif_of(modem::ModemComponent &modem) { return modem.get_esp_netif(); }
#endif
#ifdef USE_WIFI
static esp_netif_t *netif_of(wifi::WiFiComponent &wifi) { return wifi.get_esp_netif_sta(); }
#endif

/// The netif of `interface` while it is connected, nullptr otherwise.
static esp_netif_t *connected_netif(NetworkInterface interface) {
  return with_interface_component<esp_netif_t *>(
      interface, nullptr, [](auto &component) { return component.is_connected() ? netif_of(component) : nullptr; });
}

// True when lwIP's global DNS table holds the netif's own servers. Call with the lwIP core lock held.
static bool dns_is_netifs(esp_netif_t *netif) {
  for (auto type : {ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP}) {
    esp_netif_dns_info_t own{};
    if (esp_netif_get_dns_info(netif, type, &own) != ESP_OK)
      return true;
    if (IPAddress(&own.ip) != IPAddress(dns_getserver(type)))
      return false;
  }
  return true;
}

void NetworkComponent::loop() {
  // Pin the default route to the first connected interface in the user's priority order that
  // carries traffic (with network: check:; without it, every connected interface counts as
  // carrying traffic). ESP-IDF's own route_prio selection would always favor WiFi over the others.
  // One snapshot of the netifs feeds the check and the choice, so an interface dropping in between
  // cannot pair one interface with another's netif.
  constexpr size_t count = PRIORITY_ORDER.size();
  std::array<esp_netif_t *, count> netifs{};
  for (size_t i = 0; i < count; i++)
    netifs[i] = connected_netif(PRIORITY_ORDER[i]);
  auto connected = [&netifs](size_t index) { return netifs[index] != nullptr; };
#ifdef USE_NETWORK_UPLINK_CHECK
  this->uplink_check_.update(netifs, App.get_loop_component_start_time());
  auto healthy = [this](size_t index) { return this->uplink_check_.is_healthy(index); };
#else
  auto healthy = [](size_t) { return true; };
#endif
  const size_t index = select_uplink(count, connected, healthy);
  esp_netif_t *best = index < count ? netifs[index] : nullptr;
  const NetworkInterface active = index < count ? PRIORITY_ORDER[index] : NetworkInterface::NETWORK_INTERFACE_NONE;
  if (active != this->active_interface_) {
    this->active_interface_ = active;
#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
    for (auto *listener : this->active_interface_listeners_)
      listener->on_active_interface(active);
#endif
  }
  if (best == nullptr) {
    // Forget the last winner: stopping its netif cleared lwIP's default route and
    // IDF's manual override suppresses re-election, so reconnect must re-assert it.
    this->default_netif_ = nullptr;
    return;
  }
  // Set when only lwIP's DNS table needs repairing; logged at debug, not as an interface change.
  bool dns_only = false;
  if (best == this->default_netif_) {
    // Same winner as the last assert. Still re-assert if lwIP's default route is
    // not the winner's netif: a winner whose netif bounced down and up between two
    // polls would otherwise stay routeless (stopping a netif nulls lwIP's
    // netif_default). Checking lwIP directly keeps this independent of IDF's
    // re-election bookkeeping (esp_netif_get_default_netif() cannot detect it).
    // Throttled: LwIPLock is the global lwIP core mutex, and this branch runs on
    // every pass once the route has settled.
    const uint32_t now = App.get_loop_component_start_time();
    if (now - this->last_route_check_ < ROUTE_CHECK_INTERVAL_MS)
      return;
    this->last_route_check_ = now;
    bool route_is_ours;
    bool dns_is_ours;
    {
      LwIPLock lock;
      route_is_ours = static_cast<void *>(netif_default) == esp_netif_get_netif_impl(best);
      // DHCP starting on another netif empties lwIP's DNS table, and the manual default
      // stops ESP-IDF from refilling it (espressif/esp-idf#19082); re-asserting copies it back.
      dns_is_ours = route_is_ours && dns_is_netifs(best);
    }
    if (dns_is_ours)
      return;
    dns_only = route_is_ours;
  }
  esp_err_t err = esp_netif_set_default_netif(best);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Failed to set default interface: (%d) %s", err, esp_err_to_name(err));
    // Cache the intent anyway: subsequent passes take the same-winner branch
    // above, so retries are throttled to ROUTE_CHECK_INTERVAL_MS and the lwIP
    // verification keeps re-attempting until the route is actually ours.
    this->default_netif_ = best;
    this->last_route_check_ = App.get_loop_component_start_time();
    return;
  }
  this->default_netif_ = best;
  if (dns_only) {
    ESP_LOGD(TAG, "DNS servers restored from %s", esp_netif_get_desc(best));
  } else {
    ESP_LOGI(TAG, "Default interface: %s", esp_netif_get_desc(best));
  }
}
#endif  // USE_NETWORK_DEFAULT_ROUTE

}  // namespace esphome::network
#endif
