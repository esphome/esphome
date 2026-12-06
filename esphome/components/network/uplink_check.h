#pragma once
#include "esphome/core/defines.h"
#if defined(USE_NETWORK) && defined(USE_ESP32) && defined(USE_NETWORK_UPLINK_CHECK)
#include <array>
#include <cstdint>
#include <span>

#include "interface_order.h"
#include "uplink_health.h"

// Forward declaration matching esp_netif's own typedef; avoids pulling esp_netif.h
// into this header.
using esp_netif_t = struct esp_netif_obj;

namespace esphome::network {

/// The configured check targets, IPv4 addresses in host byte order.
inline constexpr uint32_t UPLINK_CHECK_TARGETS[] = {NETWORK_UPLINK_CHECK_TARGETS};

/// Tells whether a connected interface carries traffic. Each probed interface (see is_probed()) runs
/// its own rounds: the first as soon as it becomes probed, then one every `interval`. A round sends
/// one ICMP echo request to each target through a raw socket bound to the interface's own netif, so
/// the probe leaves through that interface whichever one holds the default route, and passes when
/// any target answers within `timeout`. The socket stays open while the interface is probed and is
/// closed when it stops being probed. Replies are read without waiting, from the main loop while a
/// round is open, so a probe never blocks it. A verdict only changes through rounds: it is kept
/// while the interface is not probed. State is kept per position in PRIORITY_ORDER. Steps run from
/// NetworkComponent::loop(), as does the route switch they feed, so an esphome: loop_interval longer
/// than the check's interval or timeout stretches rounds, and with them failover, to that period.
class UplinkCheck {
 public:
  void configure(uint32_t interval_ms, uint32_t timeout_ms, uint8_t failures, uint8_t successes);

  /// Runs the check one step. `netifs` holds, per position in PRIORITY_ORDER, the interface's netif
  /// while it is connected and nullptr otherwise.
  void update(std::span<esp_netif_t *const, PRIORITY_ORDER.size()> netifs, uint32_t now);
  /// False once the interface at `index` in PRIORITY_ORDER has failed enough rounds in a row.
  bool is_healthy(size_t index) const { return this->probes_[index].health.healthy; }
  void dump_config() const;

 protected:
  struct Probe {
    UplinkHealth health;
    /// Probed in the previous step; a newly probed interface starts its first round at once.
    bool probed{false};
    bool round_open{false};
    /// Sequence number of the current round; replies to an earlier one are ignored.
    uint16_t sequence{0};
    /// The raw ICMP socket, open while the interface is probed; -1 otherwise.
    int fd{-1};
    uint32_t round_start{0};
  };

  /// One step for a probed interface: reads the reply of the open round, or starts the next one.
  void step_(size_t index, esp_netif_t *netif, uint32_t now);
  void start_round_(size_t index, esp_netif_t *netif, uint32_t now);
  /// Opens the raw socket of `index` and binds it to `netif`; false when that fails.
  bool open_(size_t index, esp_netif_t *netif);
  /// Sends one echo request to every target; false when none left the interface.
  bool send_probes_(size_t index);
  /// Discards what arrived since the last round, late replies and unrelated ICMP messages, up to a
  /// few packets; a reply to an earlier round left behind is ignored by received_reply_().
  void drain_(size_t index);
  /// True when a target's echo reply to the open round arrived. Reads a few packets per call; the rest
  /// wait for the next one.
  bool received_reply_(size_t index);
  /// Closes the socket of an interface that is no longer probed.
  void stop_(size_t index);
  void record_(size_t index, bool passed);

  std::array<Probe, PRIORITY_ORDER.size()> probes_{};
  uint32_t interval_ms_{0};
  uint32_t timeout_ms_{0};
  uint8_t failures_{0};
  uint8_t successes_{0};
};

}  // namespace esphome::network
#endif
