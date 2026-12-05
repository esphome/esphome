#pragma once
#include "esphome/core/defines.h"
#ifdef USE_NETWORK
#include <span>
#include <string>
#include "esphome/core/helpers.h"
#include "interface_order.h"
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

/// Calls `fn` with the component of `interface` and returns its result, or `none` when that interface is not
/// built in or its component does not exist. Every per-interface lookup goes through here, so all of them
/// cover the same interface types (those of network: priority:) with the same null check.
template<typename R, typename Fn> R with_interface_component(NetworkInterface interface, R none, Fn &&fn) {
  switch (interface) {
#ifdef USE_ETHERNET
    case NetworkInterface::NETWORK_INTERFACE_ETHERNET:
      if (ethernet::global_eth_component != nullptr)
        return fn(*ethernet::global_eth_component);
      break;
#endif
#ifdef USE_MODEM
    case NetworkInterface::NETWORK_INTERFACE_MODEM:
      if (modem::global_modem_component != nullptr)
        return fn(*modem::global_modem_component);
      break;
#endif
#ifdef USE_WIFI
    case NetworkInterface::NETWORK_INTERFACE_WIFI:
      if (wifi::global_wifi_component != nullptr)
        return fn(*wifi::global_wifi_component);
      break;
#endif
    default:
      break;
  }
  return none;
}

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
/// The addresses of the interface the device is reached through. With network: priority:, that is the
/// interface holding the default route where NetworkComponent arbitrates it (ESP32 with more than one
/// listed interface), otherwise the first connected one in that order; the first listed while none is.
IPAddresses get_ip_addresses();

}  // namespace esphome::network
#endif
