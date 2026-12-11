#include "util.h"
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <utility>
#ifdef USE_NETWORK
#ifdef USE_NETWORK_DEFAULT_ROUTE
#include "network_component.h"
#endif

namespace esphome::network {

#if defined(USE_ESP32) && USE_NETWORK_IPV6
ESPHOME_LOG_TAG(TAG, "network");

void fill_ip6_addresses(esp_netif_t *netif, IPAddresses &addresses) {
  esp_ip6_addr_t ip6s[CONFIG_LWIP_IPV6_NUM_ADDRESSES];
  size_t count = esp_netif_get_all_ip6(netif, ip6s);
  // Slot 0 holds the IPv4 address; without IPv4 the first IPv6 address takes it, so it reads as the primary one
  constexpr size_t first = USE_NETWORK_IPV4 ? 1 : 0;
  if constexpr (first == 0) {
    // Lead with a routable address; the link-local one comes first from esp-netif and is useless off-link
    for (size_t i = 1; i < count; i++) {
      if (esp_netif_ip6_get_addr_type(&ip6s[0]) != ESP_IP6_ADDR_IS_LINK_LOCAL)
        break;
      std::swap(ip6s[0], ip6s[i]);
    }
  }
  if (count > addresses.size() - first) {
    // Warn once per interface
    static esp_netif_t *warned[3]{};
    for (auto &slot : warned) {
      if (slot == netif) {
        break;
      }
      if (slot == nullptr) {
        slot = netif;
        ESP_LOGW(TAG, "%s has %zu IPv6 addresses, only %zu are reported", esp_netif_get_desc(netif), count,
                 addresses.size() - first);
        break;
      }
    }
    count = addresses.size() - first;
  }
  for (size_t i = 0; i < count; i++) {
    addresses[i + first] = IPAddress(&ip6s[i]);
  }
}
#endif

// The order of the components is important: WiFi should come after any possible main interfaces (it may be used as
// an AP that uses a previous interface for NAT).

bool is_disabled() {
  // The network is disabled only when every configured interface with a
  // disable() lifecycle is disabled; one enabled interface means traffic can flow.
  bool disabled = false;
#ifdef USE_MODEM
  if (modem::global_modem_component != nullptr) {
    if (!modem::global_modem_component->is_disabled())
      return false;
    disabled = true;
  }
#endif

#ifdef USE_WIFI
  if (wifi::global_wifi_component != nullptr) {
    if (!wifi::global_wifi_component->is_disabled())
      return false;
    disabled = true;
  }
#endif

#ifdef USE_ETHERNET
  if (ethernet::global_eth_component != nullptr) {
    if (!ethernet::global_eth_component->is_disabled())
      return false;
    disabled = true;
  }
#endif
  return disabled;
}

static bool interface_connected(NetworkInterface interface) {
  return with_interface_component(interface, false, [](auto &component) { return component.is_connected(); });
}

/// With network: priority:, the interface get_ip_addresses() reports.
static NetworkInterface reported_interface() {
  NetworkInterface interface = NetworkInterface::NETWORK_INTERFACE_NONE;
#ifdef USE_NETWORK_DEFAULT_ROUTE
  // The arbitration may pass over a connected interface, so ask it rather than repeat its choice
  if (global_network_component != nullptr)
    interface = global_network_component->get_active_interface();
#endif
  // The arbitration decides once per loop pass. When its choice has dropped since, or nothing was connected
  // then, report the first connected interface rather than the addresses of one that is down
  if (!interface_connected(interface))
    interface = first_connected(PRIORITY_ORDER, interface_connected);
  if (interface == NetworkInterface::NETWORK_INTERFACE_NONE && !PRIORITY_ORDER.empty())
    interface = PRIORITY_ORDER[0];
  return interface;
}

const char *get_use_address_to(std::span<char, USE_ADDRESS_BUFFER_SIZE> buf) {
  // Global component pointers are guaranteed to be set by component constructors when USE_* is defined.
  const char *addr = nullptr;
  if constexpr (!PRIORITY_ORDER.empty()) {
    // The first listed interface, connected or not: use_address is configuration, and the host
    // tools that resolve the device through it cannot know which interface is up.
    addr = with_interface_component<const char *>(PRIORITY_ORDER[0], nullptr,
                                                  [](auto &component) { return component.get_use_address(); });
  } else {
#if defined(USE_ETHERNET)
    addr = ethernet::global_eth_component->get_use_address();
#elif defined(USE_MODEM)
    addr = modem::global_modem_component->get_use_address();
#elif defined(USE_WIFI)
    addr = wifi::global_wifi_component->get_use_address();
#elif defined(USE_OPENTHREAD)
    addr = openthread::global_openthread_component->get_use_address();
#endif
  }
  if (addr != nullptr && addr[0] != '\0')
    return addr;
  // No explicit use_address configured: the address is the runtime device name
  // (which includes the MAC suffix when name_add_mac_suffix is enabled) plus ".local"
  const auto &name = App.get_name();
  make_name_with_suffix_to(buf.data(), buf.size(), name.c_str(), name.size(), '.', "local", 5);
  return buf.data();
}

network::IPAddresses get_ip_addresses() {
  if constexpr (!PRIORITY_ORDER.empty()) {
    return with_interface_component(reported_interface(), IPAddresses{},
                                    [](auto &component) { return component.get_ip_addresses(); });
  }
#ifdef USE_ETHERNET
  if (ethernet::global_eth_component != nullptr)
    return ethernet::global_eth_component->get_ip_addresses();
#endif

#ifdef USE_MODEM
  if (modem::global_modem_component != nullptr)
    return modem::global_modem_component->get_ip_addresses();
#endif

#ifdef USE_WIFI
  if (wifi::global_wifi_component != nullptr)
    return wifi::global_wifi_component->get_ip_addresses();
#endif
#ifdef USE_OPENTHREAD
  if (openthread::global_openthread_component != nullptr)
    return openthread::global_openthread_component->get_ip_addresses();
#endif
  return {};
}

}  // namespace esphome::network
#endif
