#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "esphome/components/network/interface_order.h"

namespace esphome::network::testing {

using enum NetworkInterface;

static constexpr std::array<NetworkInterface, 2> WIFI_FIRST{NETWORK_INTERFACE_WIFI, NETWORK_INTERFACE_MODEM};
static constexpr std::array<NetworkInterface, 2> MODEM_FIRST{NETWORK_INTERFACE_MODEM, NETWORK_INTERFACE_WIFI};

/// A predicate reporting the given interfaces as connected.
static auto connected(const std::vector<NetworkInterface> &up) {
  return [up](NetworkInterface interface) {
    for (NetworkInterface candidate : up) {
      if (candidate == interface)
        return true;
    }
    return false;
  };
}

struct FirstConnectedCase {
  const char *name;
  std::span<const NetworkInterface> order;
  std::vector<NetworkInterface> up;
  NetworkInterface expected;
};

TEST(NetworkInterfaceOrder, FirstConnected) {
  const FirstConnectedCase cases[] = {
      {"both up, first listed wins",
       WIFI_FIRST,
       {NETWORK_INTERFACE_WIFI, NETWORK_INTERFACE_MODEM},
       NETWORK_INTERFACE_WIFI},
      {"both up, reversed order",
       MODEM_FIRST,
       {NETWORK_INTERFACE_WIFI, NETWORK_INTERFACE_MODEM},
       NETWORK_INTERFACE_MODEM},
      {"first down, falls back to second", WIFI_FIRST, {NETWORK_INTERFACE_MODEM}, NETWORK_INTERFACE_MODEM},
      {"only first up", WIFI_FIRST, {NETWORK_INTERFACE_WIFI}, NETWORK_INTERFACE_WIFI},
      {"none up", WIFI_FIRST, {}, NETWORK_INTERFACE_NONE},
      {"unlisted interface up is ignored", WIFI_FIRST, {NETWORK_INTERFACE_ETHERNET}, NETWORK_INTERFACE_NONE},
      {"empty order", {}, {NETWORK_INTERFACE_WIFI}, NETWORK_INTERFACE_NONE},
  };
  for (const auto &c : cases) {
    EXPECT_EQ(first_connected(c.order, connected(c.up)), c.expected) << c.name;
  }
}

TEST(NetworkInterfaceOrder, StopsAtFirstConnected) {
  // Interfaces after the first connected one are not queried
  int queried = 0;
  first_connected(WIFI_FIRST, [&queried](NetworkInterface) {
    queried++;
    return true;
  });
  EXPECT_EQ(queried, 1);
}

TEST(NetworkInterfaceOrder, InterfaceName) {
  // Log messages name the interface the way network: priority: spells it
  EXPECT_STREQ(LOG_STR_ARG(interface_name(NETWORK_INTERFACE_ETHERNET)), "ethernet");
  EXPECT_STREQ(LOG_STR_ARG(interface_name(NETWORK_INTERFACE_WIFI)), "wifi");
  EXPECT_STREQ(LOG_STR_ARG(interface_name(NETWORK_INTERFACE_MODEM)), "modem");
  EXPECT_STREQ(LOG_STR_ARG(interface_name(NETWORK_INTERFACE_NONE)), "none");
}

}  // namespace esphome::network::testing
