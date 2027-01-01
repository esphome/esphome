#pragma once
#include "esphome/core/defines.h"
#ifdef USE_NETWORK
#include <span>
#include <string>
#include "esphome/core/helpers.h"
#include "ip_address.h"

#ifdef USE_ETHERNET
#include "esphome/components/ethernet/ethernet_component.h"
#endif
#ifdef USE_MODEM
#include "esphome/components/modem/modem_component.h"
#endif
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_OPENTHREAD
#include "esphome/components/openthread/openthread.h"
#endif
#ifdef USE_ESP32
#include "esp_netif.h"
#endif

namespace esphome::network {

#if defined(USE_ESP32) && USE_NETWORK_IPV6
/// Copies the IPv6 addresses of an esp_netif into `addresses[1..]`, warning once when some do not fit.
void fill_ip6_addresses(esp_netif_t *netif, IPAddresses &addresses);
#endif

// The order of the components is important: WiFi should come after any possible main interfaces (it may be used as
// an AP that uses a previous interface for NAT).

/// Return whether the node is connected to the network (through wifi, eth, ...)
ESPHOME_ALWAYS_INLINE inline bool is_connected() {
  // With a single interface enabled the checks below collapse to `if (x) return true; return false;`, which
  // clang-tidy wants folded into one return. Keep the per-interface form so every enabled interface is checked.
  // NOLINTBEGIN(readability-simplify-boolean-expr)
#ifdef USE_ETHERNET
  if (ethernet::global_eth_component != nullptr && ethernet::global_eth_component->is_connected())
    return true;
#endif

#ifdef USE_MODEM
  if (modem::global_modem_component != nullptr && modem::global_modem_component->is_connected())
    return true;
#endif

#ifdef USE_WIFI
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected())
    return true;
#endif

#if defined(USE_OPENTHREAD) && !defined(USE_OPENTHREAD_BORDER_ROUTER)
  // A border router is reached over its Wi-Fi backbone, so the Thread link alone does not count
  if (openthread::global_openthread_component != nullptr && openthread::global_openthread_component->is_connected())
    return true;
#endif

#ifdef USE_HOST
  return true;  // Assume it's connected
#endif
  return false;
  // NOLINTEND(readability-simplify-boolean-expr)
}

/// The network interface currently providing connectivity, in priority order when more than one
/// is connected. Modem has no value yet (no matching API wire value); while a modem is the primary
/// connected interface the result is NETWORK_TYPE_NONE, same as no interface being connected at all.
/// Numbered to match api::enums::NetworkType so api_connection.cpp can cast instead of switching;
/// keep the two in sync.
enum class NetworkType : uint8_t {
  NETWORK_TYPE_NONE = 0,
  NETWORK_TYPE_WIFI = 1,
  NETWORK_TYPE_ETHERNET = 2,
  NETWORK_TYPE_THREAD = 3,
};

/// Return which interface the device is currently reachable through: ethernet, wifi, modem, thread,
/// with wifi lifted to the front by USE_NETWORK_PRIMARY_INTERFACE_WIFI. Wifi comes before the modem
/// because the modem is not part of the default-route arbitration, and ESP-IDF's route priorities
/// (wifi station 100, PPP 20) give wifi the default route when both are connected.
ESPHOME_ALWAYS_INLINE inline NetworkType get_network_type() {
#if defined(USE_NETWORK_PRIMARY_INTERFACE_WIFI) && defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected())
    return NetworkType::NETWORK_TYPE_WIFI;
#endif

#ifdef USE_ETHERNET
  if (ethernet::global_eth_component != nullptr && ethernet::global_eth_component->is_connected())
    return NetworkType::NETWORK_TYPE_ETHERNET;
#endif

#if !defined(USE_NETWORK_PRIMARY_INTERFACE_WIFI) && defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected())
    return NetworkType::NETWORK_TYPE_WIFI;
#endif

#ifdef USE_MODEM
  // No wire value for modem yet; do not fall through to thread while the modem is up
  if (modem::global_modem_component != nullptr && modem::global_modem_component->is_connected())
    return NetworkType::NETWORK_TYPE_NONE;
#endif

#if defined(USE_OPENTHREAD) && !defined(USE_OPENTHREAD_BORDER_ROUTER)
  if (openthread::global_openthread_component != nullptr && openthread::global_openthread_component->is_connected())
    return NetworkType::NETWORK_TYPE_THREAD;
#endif

  return NetworkType::NETWORK_TYPE_NONE;
}

/// Return whether the network is disabled: every configured interface with a
/// disable() lifecycle (modem, wifi, ethernet) is disabled.
bool is_disabled();
/// Buffer size for get_use_address_to(): 63-char DNS label + ".local" + null terminator
static constexpr size_t USE_ADDRESS_BUFFER_SIZE = 70;
/// Get the active network address for logging. Returns the explicitly configured
/// use_address when one was set (from the highest-priority interface when
/// network: priority: is configured), otherwise formats "<name>.local" from the runtime
/// device name into buf (so it includes the MAC suffix from name_add_mac_suffix).
const char *get_use_address_to(std::span<char, USE_ADDRESS_BUFFER_SIZE> buf);
IPAddresses get_ip_addresses();

}  // namespace esphome::network
#endif
