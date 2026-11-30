#pragma once

#include "headers.h"

#if defined(USE_SOCKET_IMPL_LWIP_TCP) || defined(USE_SOCKET_IMPL_LWIP_SOCKETS) || defined(USE_SOCKET_IMPL_BSD_SOCKETS)

#ifdef USE_SOCKET_IPV4_ALLOW
#include "ipv4_allow.h"
#endif
#include "socket.h"
#include "tcp_client_link.h"

#include <cstdint>
#include <memory>

namespace esphome::socket {

/// The server side of a bridged TCP link: owns the listen socket and the
/// allow list. The link supplies the listen port and the retry backoff;
/// accept() hands each admitted socket to the caller.
class TcpListener {
 public:
#ifdef USE_SOCKET_IPV4_ALLOW
  void set_allow(const Ipv4AllowEntry *entries, size_t count) { this->allow_.set(entries, count); }
#endif

  /// Call from setup(); tag names the log lines.
  void begin(const char *tag) { this->tag_ = tag; }
  /// Server state machine; call every loop. may_accept lets the caller hold
  /// accepts until its own disconnect edge has run. A peer that arrives while
  /// link is connected is sent reject_msg and closed instead of waiting in the
  /// backlog; leaving reject_msg unset keeps it queued.
  void poll(TcpClientLinkBase &link, bool may_accept, const char *reject_msg = nullptr);
  /// Opens the listen socket on link's port after its backoff; true when a connection waits.
  /// A backlog of 1 serves one client at a time; a second waits in the stack until the first drops.
  bool poll_listen(TcpClientLinkBase &link, uint8_t backlog = 1) {
    if (this->listen_ == nullptr) {
      if (!link.in_backoff()) {
        this->try_listen_(link, backlog);
      }
      return false;
    }
    return this->listen_->ready();
  }
  /// Accepts a waiting connection that the allow list admits, or returns nullptr.
  /// A listener error closes the listen socket until link's backoff has passed.
  /// log is false for a peer that is about to be rejected, so it is not logged as connected.
  std::unique_ptr<Socket> accept(TcpClientLinkBase &link, bool log = true);
  void close() { this->listen_.reset(); }
  /// One config line per allowed network.
  void dump_config() const;

 protected:
  void try_listen_(TcpClientLinkBase &link, uint8_t backlog);
  /// One rate limited line: a client retrying in a loop must not fill the log.
  void log_rejected_();

  std::unique_ptr<ListenSocket> listen_;
  const char *tag_{nullptr};
  uint32_t last_reject_log_ms_{0};
#ifdef USE_SOCKET_IPV4_ALLOW
  Ipv4Allow allow_;
#endif
};

}  // namespace esphome::socket

#endif
