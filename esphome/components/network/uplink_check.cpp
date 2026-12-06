#include "uplink_check.h"
#if defined(USE_NETWORK) && defined(USE_ESP32) && defined(USE_NETWORK_UPLINK_CHECK)
#include "esphome/core/log.h"

#include <cerrno>
#include <cinttypes>
#include <cstring>

#include "esp_err.h"
#include "esp_netif.h"
#include "lwip/def.h"
#include "lwip/inet_chksum.h"
#include "lwip/prot/icmp.h"
#include "lwip/prot/ip4.h"
#include "lwip/sockets.h"

namespace esphome::network {

ESPHOME_LOG_TAG(TAG, "network");

// Echo identifier of the probes at position 0 in the priority order; each position adds its index.
// Sockets are bound to one netif each, the separate identifiers only keep a stray reply from being
// counted for another interface.
static constexpr uint16_t ECHO_ID_BASE = 0x4E43;
// Packets read from one socket per call. Unrelated ICMP traffic arriving faster than the loop reads
// it must not keep a call busy; what is left is read on a later pass.
static constexpr uint8_t MAX_PACKETS_PER_CALL = 8;

/// Whether `addr`, in network byte order, is one of the configured targets.
static bool is_target(uint32_t addr) {
  for (uint32_t target : UPLINK_CHECK_TARGETS) {
    if (lwip_htonl(target) == addr)
      return true;
  }
  return false;
}

void UplinkCheck::configure(uint32_t interval_ms, uint32_t timeout_ms, uint8_t failures, uint8_t successes) {
  this->interval_ms_ = interval_ms;
  this->timeout_ms_ = timeout_ms;
  this->failures_ = failures;
  this->successes_ = successes;
}

void UplinkCheck::update(std::span<esp_netif_t *const, PRIORITY_ORDER.size()> netifs, uint32_t now) {
  constexpr size_t count = PRIORITY_ORDER.size();
  auto connected = [&netifs](size_t index) { return netifs[index] != nullptr; };
  auto healthy = [this](size_t index) { return this->probes_[index].health.healthy; };

  // Decided for all positions before any round is recorded, so a verdict changing in this step
  // cannot change what another position does in the same step
  std::array<bool, count> probed{};
  for (size_t i = 0; i < count; i++)
    probed[i] = is_probed(i, count, connected, healthy);
  for (size_t i = 0; i < count; i++) {
    if (probed[i]) {
      this->step_(i, netifs[i], now);
    } else {
      this->stop_(i);
    }
  }
}

void UplinkCheck::step_(size_t index, esp_netif_t *netif, uint32_t now) {
  Probe &probe = this->probes_[index];
  if (!probe.probed) {
    // Newly probed: the first round starts now, not an interval later
    probe.probed = true;
    this->start_round_(index, netif, now);
    return;
  }
  if (probe.round_open) {
    if (this->received_reply_(index)) {
      probe.round_open = false;
      this->record_(index, true);
    } else if (now - probe.round_start >= this->timeout_ms_) {
      probe.round_open = false;
      this->record_(index, false);
    }
    return;
  }
  if (now - probe.round_start >= this->interval_ms_)
    this->start_round_(index, netif, now);
}

void UplinkCheck::start_round_(size_t index, esp_netif_t *netif, uint32_t now) {
  Probe &probe = this->probes_[index];
  probe.round_start = now;
  // A socket that cannot be opened is a local resource problem and says nothing about the uplink:
  // the verdict stays, and the next round tries again
  if (probe.fd < 0 && !this->open_(index, netif))
    return;
  this->drain_(index);
  probe.sequence++;
  if (this->send_probes_(index)) {
    probe.round_open = true;
  } else {
    // Nothing left through the interface, which is what the check looks for
    this->record_(index, false);
  }
}

bool UplinkCheck::open_(size_t index, esp_netif_t *netif) {
  const LogString *name = interface_name(PRIORITY_ORDER[index]);
  const int fd = lwip_socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
  if (fd < 0) {
    ESP_LOGW(TAG, "Uplink check: no socket for %s (errno %d)", LOG_STR_ARG(name), errno);
    return false;
  }
  // Bound to the interface's own netif, so the probe leaves through it and only replies that
  // arrive on it are read, whichever interface holds the default route.
  struct ifreq ifr{};
  const esp_err_t err = esp_netif_get_netif_impl_name(netif, ifr.ifr_name);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Uplink check: no netif name for %s: %s", LOG_STR_ARG(name), esp_err_to_name(err));
    lwip_close(fd);
    return false;
  }
  if (lwip_setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof(ifr)) != 0) {
    ESP_LOGW(TAG, "Uplink check: cannot bind a socket to %s (errno %d)", LOG_STR_ARG(name), errno);
    lwip_close(fd);
    return false;
  }
  this->probes_[index].fd = fd;
  return true;
}

bool UplinkCheck::send_probes_(size_t index) {
  Probe &probe = this->probes_[index];
  struct icmp_echo_hdr echo{};
  ICMPH_TYPE_SET(&echo, ICMP_ECHO);
  ICMPH_CODE_SET(&echo, 0);
  echo.id = lwip_htons(ECHO_ID_BASE + index);
  echo.seqno = lwip_htons(probe.sequence);
  echo.chksum = inet_chksum(&echo, sizeof(echo));

  bool sent = false;
  for (uint32_t target : UPLINK_CHECK_TARGETS) {
    struct sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = lwip_htonl(target);
    if (lwip_sendto(probe.fd, &echo, sizeof(echo), 0, reinterpret_cast<struct sockaddr *>(&to), sizeof(to)) ==
        static_cast<ssize_t>(sizeof(echo))) {
      sent = true;
    }
  }
  if (!sent) {
    ESP_LOGV(TAG, "Uplink check: %s cannot send (errno %d)", LOG_STR_ARG(interface_name(PRIORITY_ORDER[index])), errno);
  }
  return sent;
}

void UplinkCheck::drain_(size_t index) {
  uint8_t packet[IP_HLEN_MAX + sizeof(icmp_echo_hdr)];
  for (uint8_t i = 0; i < MAX_PACKETS_PER_CALL; i++) {
    if (lwip_recv(this->probes_[index].fd, packet, sizeof(packet), MSG_DONTWAIT) <= 0)
      return;
  }
}

bool UplinkCheck::received_reply_(size_t index) {
  const Probe &probe = this->probes_[index];
  // Raw IPv4 sockets deliver the IP header in front of the ICMP message
  alignas(4) uint8_t packet[IP_HLEN_MAX + sizeof(icmp_echo_hdr)];
  const uint16_t id = lwip_htons(ECHO_ID_BASE + index);
  const uint16_t sequence = lwip_htons(probe.sequence);
  for (uint8_t i = 0; i < MAX_PACKETS_PER_CALL; i++) {
    const ssize_t len = lwip_recv(probe.fd, packet, sizeof(packet), MSG_DONTWAIT);
    if (len <= 0)
      return false;
    const auto *header = reinterpret_cast<const struct ip_hdr *>(packet);
    const size_t header_len = IPH_HL_BYTES(header);
    if (static_cast<size_t>(len) < header_len + sizeof(icmp_echo_hdr))
      continue;
    struct icmp_echo_hdr echo;
    memcpy(&echo, packet + header_len, sizeof(echo));
    // Identifier and sequence alone are easy to repeat; only an answer from a target passes the round
    if (ICMPH_TYPE(&echo) == ICMP_ER && echo.id == id && echo.seqno == sequence &&
        is_target(ip4_addr_get_u32(&header->src)))
      return true;
  }
  return false;
}

void UplinkCheck::stop_(size_t index) {
  Probe &probe = this->probes_[index];
  probe.probed = false;
  probe.round_open = false;
  // A streak counts consecutive rounds; the verdict itself stays until rounds change it
  probe.health.streak = 0;
  if (probe.fd >= 0) {
    lwip_close(probe.fd);
    probe.fd = -1;
  }
}

void UplinkCheck::record_(size_t index, bool passed) {
  const LogString *name = interface_name(PRIORITY_ORDER[index]);
  ESP_LOGV(TAG, "Uplink check: %s %s", LOG_STR_ARG(name),
           passed ? LOG_STR_LITERAL("answered") : LOG_STR_LITERAL("no answer"));
  UplinkHealth &health = this->probes_[index].health;
  if (!health.record(passed, this->failures_, this->successes_))
    return;
  if (health.healthy) {
    ESP_LOGI(TAG, "Uplink check: %s carries traffic again", LOG_STR_ARG(name));
  } else {
    ESP_LOGI(TAG, "Uplink check: %s carries no traffic, no target answered in %u rounds", LOG_STR_ARG(name),
             this->failures_);
  }
}

void UplinkCheck::dump_config() const {
  ESP_LOGCONFIG(TAG,
                "  Uplink check:\n"
                "    Interval: %" PRIu32 " ms\n"
                "    Timeout: %" PRIu32 " ms\n"
                "    Failures: %u\n"
                "    Successes: %u",
                this->interval_ms_, this->timeout_ms_, this->failures_, this->successes_);
  for (uint32_t target : UPLINK_CHECK_TARGETS) {
    ESP_LOGCONFIG(TAG, "    Target: %" PRIu32 ".%" PRIu32 ".%" PRIu32 ".%" PRIu32, target >> 24, (target >> 16) & 0xFF,
                  (target >> 8) & 0xFF, target & 0xFF);
  }
}

}  // namespace esphome::network
#endif
