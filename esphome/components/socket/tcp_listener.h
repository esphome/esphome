#pragma once

#include "headers.h"

#if defined(USE_SOCKET_IMPL_LWIP_TCP) || defined(USE_SOCKET_IMPL_LWIP_SOCKETS) || defined(USE_SOCKET_IMPL_BSD_SOCKETS)

#ifdef USE_SOCKET_IPV4_ALLOW
#include "ipv4_allow.h"
#endif
#include "socket.h"
#include "tcp_client_link.h"

#include "esphome/core/progmem.h"

#include <cstddef>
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
  ///
  /// reject_msg is a ProgmemStr (wrap literals with F(...) / ESPHOME_F(...)):
  /// its bytes are read across polls, so it must be static flash storage.
  ///
  /// Rejecting a peer needs a second TCP socket: accept() runs while the live
  /// peer's socket is still open, so a caller that enables rejection must also
  /// reserve one extra socket (e.g. socket.consume_sockets(1, ...)). Without it
  /// a full socket pool leaves accept() unable to take the newcomer and the
  /// message is never sent.
  void poll(TcpClientLinkBase &link, bool may_accept, ProgmemStr reject_msg = nullptr);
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
#ifdef USE_SOCKET_TCP_LISTENER_REJECT
  /// One rate limited line: a client retrying in a loop must not fill the log.
  void log_rejected_();
  /// Begin turning a freshly accepted newcomer away; keeps reject_msg and queues the first write.
  void start_reject_(std::unique_ptr<Socket> client, ProgmemStr reject_msg);
  /// Advance the in-flight reject socket; call every poll until it is closed.
  void drain_reject_();
#endif

  std::unique_ptr<ListenSocket> listen_;
  const char *tag_{nullptr};
#ifdef USE_SOCKET_TCP_LISTENER_REJECT
  uint32_t last_reject_log_ms_{0};
  // A rejected peer whose message has not fully drained yet; at most one at a time.
  std::unique_ptr<Socket> reject_socket_;
  // The reject text is a ProgmemStr (flash string); only the pointer is kept.
  ProgmemStr reject_msg_{nullptr};
  size_t reject_len_{0};
  size_t reject_sent_{0};
  uint32_t reject_deadline_ms_{0};
#endif
#ifdef USE_SOCKET_IPV4_ALLOW
  Ipv4Allow allow_;
#endif
};

}  // namespace esphome::socket

#endif
