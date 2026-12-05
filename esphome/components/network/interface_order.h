#pragma once
#include "esphome/core/defines.h"
#ifdef USE_NETWORK
#include <cstdint>
#include <span>

#include "esphome/core/log.h"

namespace esphome::network {

/// A network interface type that can appear in network: priority:.
enum class NetworkInterface : uint8_t {
  NETWORK_INTERFACE_NONE,
  NETWORK_INTERFACE_ETHERNET,
  NETWORK_INTERFACE_WIFI,
  NETWORK_INTERFACE_MODEM,
};

/// The interface's name as written in network: priority:, for log messages.
inline const LogString *interface_name(NetworkInterface interface) {
  switch (interface) {
    case NetworkInterface::NETWORK_INTERFACE_NONE:
      return LOG_STR("none");
    case NetworkInterface::NETWORK_INTERFACE_ETHERNET:
      return LOG_STR("ethernet");
    case NetworkInterface::NETWORK_INTERFACE_WIFI:
      return LOG_STR("wifi");
    case NetworkInterface::NETWORK_INTERFACE_MODEM:
      return LOG_STR("modem");
  }
  return LOG_STR("unknown");
}

/// The first interface in `order` for which `is_connected` returns true; NETWORK_INTERFACE_NONE if none is.
template<typename IsConnected>
NetworkInterface first_connected(std::span<const NetworkInterface> order, IsConnected &&is_connected) {
  for (NetworkInterface interface : order) {
    if (is_connected(interface))
      return interface;
  }
  return NetworkInterface::NETWORK_INTERFACE_NONE;
}

#ifdef NETWORK_PRIORITY_ORDER
inline constexpr NetworkInterface PRIORITY_ORDER_ENTRIES[] = {NETWORK_PRIORITY_ORDER};
/// The interfaces of network: priority:, in declared order. Validation makes it name every configured one.
inline constexpr std::span<const NetworkInterface> PRIORITY_ORDER{PRIORITY_ORDER_ENTRIES};
#else
/// Empty without network: priority:. Code that differs with and without the list tests
/// PRIORITY_ORDER.empty() with if constexpr rather than #ifdef, so every build compiles and checks
/// both paths and clang-tidy sees the one its defines do not select.
inline constexpr std::span<const NetworkInterface> PRIORITY_ORDER{};
#endif

}  // namespace esphome::network
#endif
