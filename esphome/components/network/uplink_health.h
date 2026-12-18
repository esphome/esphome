#pragma once
#include "esphome/core/defines.h"
#ifdef USE_NETWORK
#include <cstddef>
#include <cstdint>

namespace esphome::network {

/// The traffic-check verdict on one interface. An interface counts as healthy until `failures`
/// consecutive rounds fail, then as unhealthy until `successes` consecutive rounds pass. A round
/// that agrees with the current verdict clears the streak, so one lost probe in a series of good
/// ones never moves the default route, and one answered probe on a dead uplink never moves it back.
struct UplinkHealth {
  bool healthy{true};
  /// Consecutive rounds contradicting `healthy`.
  uint8_t streak{0};

  /// Records one round; returns true when the verdict changed.
  bool record(bool passed, uint8_t failures, uint8_t successes) {
    if (passed == this->healthy) {
      this->streak = 0;
      return false;
    }
    if (++this->streak < (this->healthy ? failures : successes))
      return false;
    this->healthy = passed;
    this->streak = 0;
    return true;
  }
};

// The functions below work on positions in the priority order (0 ranks highest), the same
// positions the traffic check keeps its per-interface state in.

/// The position to route through: the first connected one that is healthy; while every connected
/// one is unhealthy, the first connected one (a route through a doubtful interface beats none);
/// `count` when none is connected. Without the traffic check every interface is healthy, so this
/// is the first connected one. Every connected interface can be unhealthy because a verdict is
/// kept while the interface is not probed: when the interfaces below one found dead disconnect, it
/// is left as the lowest-ranked connected one, which is not probed.
template<typename IsConnected, typename IsHealthy>
size_t select_uplink(size_t count, IsConnected &&is_connected, IsHealthy &&is_healthy) {
  size_t first_connected = count;
  for (size_t i = 0; i < count; i++) {
    if (!is_connected(i))
      continue;
    if (is_healthy(i))
      return i;
    if (first_connected == count)
      first_connected = i;
  }
  return first_connected;
}

/// Whether the traffic check probes position `index`: it is connected, no healthy connected
/// interface ranks above it, and a connected interface ranks below it. The last condition means
/// an interface is only probed when there is somewhere to fail over to: the interface holding the
/// default route is probed while a lower-ranked one stands by, and the better ones it replaced
/// are probed to notice their recovery. The lowest-ranked connected interface is never probed,
/// so a cellular fallback costs no probe traffic, neither while it stands by nor while it
/// carries the traffic. It counts as healthy unless it was found dead while it still ranked
/// above another connected interface, so it takes the route whenever every interface above it
/// is found dead, whether or not it carries traffic itself.
template<typename IsConnected, typename IsHealthy>
bool is_probed(size_t index, size_t count, IsConnected &&is_connected, IsHealthy &&is_healthy) {
  if (index >= count || !is_connected(index))
    return false;
  for (size_t i = 0; i < index; i++) {
    if (is_connected(i) && is_healthy(i))
      return false;
  }
  for (size_t i = index + 1; i < count; i++) {
    if (is_connected(i))
      return true;
  }
  return false;
}

}  // namespace esphome::network
#endif
