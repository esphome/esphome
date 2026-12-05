#include "tcp_listener.h"

#if defined(USE_SOCKET_IMPL_LWIP_TCP) || defined(USE_SOCKET_IMPL_LWIP_SOCKETS) || defined(USE_SOCKET_IMPL_BSD_SOCKETS)

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include <cerrno>
#include <cstring>
#include <span>

namespace esphome::socket {

#ifdef USE_SOCKET_TCP_LISTENER_REJECT
static constexpr uint32_t REJECT_LOG_INTERVAL_MS = 5000;
// A talk-first peer with a small receive window can keep the send buffer full; give up after this.
static constexpr uint32_t REJECT_TIMEOUT_MS = 1000;
// Stack chunk copied out of the flash message per write(); small to keep loop() stack use low.
static constexpr size_t REJECT_CHUNK = 64;
#endif

void TcpListener::poll(TcpClientLinkBase &link, bool may_accept, ProgmemStr reject_msg) {
#ifdef USE_SOCKET_TCP_LISTENER_REJECT
  // A reject socket from an earlier pass needs the loop to finish draining before the next accept.
  this->drain_reject_();
#else
  (void) reject_msg;
#endif
  if (!this->poll_listen(link)) {
    return;
  }
  if (link.connected()) {
#ifdef USE_SOCKET_TCP_LISTENER_REJECT
    // No room for a second peer: with a message, turn the newcomer away on its
    // own socket and leave the live peer's link alone; without one, leave it queued.
    // While a reject socket is still draining, leave the newcomer in the backlog.
    if (reject_msg == nullptr || this->reject_socket_ != nullptr) {
      return;
    }
    if (auto client = this->accept(link, false)) {
      this->start_reject_(std::move(client), reject_msg);
      this->log_rejected_();
    }
#else
    // No room for a second peer: leave it queued in the backlog.
#endif
    return;
  }
  if (may_accept) {
    if (auto client = this->accept(link)) {
      link.adopt(std::move(client));
    }
  }
}

#ifdef USE_SOCKET_TCP_LISTENER_REJECT
void TcpListener::start_reject_(std::unique_ptr<Socket> client, ProgmemStr reject_msg) {
  // A blocking socket would stall loop() inside write(), so a setblocking failure is fatal
  // to the reject, exactly as try_listen_ treats it; drop the socket without writing.
  if (client->setblocking(false) != 0) {
    return;
  }
  int yes = 1;
  client->setsockopt(IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
  // Keep the caller's pointer, not a copy: reject_msg is a ProgmemStr in static
  // flash storage, so it stays valid for every poll that drains it. A caller
  // passing a non-static string is a caller bug.
  this->reject_msg_ = reject_msg;
  this->reject_len_ = ESPHOME_strlen_P(reject_msg);
  this->reject_sent_ = 0;
  this->reject_deadline_ms_ = App.get_loop_component_start_time() + REJECT_TIMEOUT_MS;
  this->reject_socket_ = std::move(client);
  // Queue what fits now; the rest drains on later polls.
  this->drain_reject_();
}

void TcpListener::drain_reject_() {
  if (this->reject_socket_ == nullptr) {
    return;
  }
  while (this->reject_sent_ < this->reject_len_) {
    // write() takes a RAM buffer, so copy a small chunk out of the flash string
    // first. progmem_memcpy reads flash on ESP8266 and is a plain memcpy elsewhere.
    char buf[REJECT_CHUNK];
    const size_t remaining = this->reject_len_ - this->reject_sent_;
    const size_t chunk = remaining < sizeof(buf) ? remaining : sizeof(buf);
    progmem_memcpy(buf, this->reject_msg_ + this->reject_sent_, chunk);
    const ssize_t written = this->reject_socket_->write(buf, chunk);
    if (written > 0) {
      this->reject_sent_ += static_cast<size_t>(written);
      continue;
    }
    if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
      // Send buffer full: keep the socket for the next poll unless the deadline has passed.
      if (static_cast<int32_t>(App.get_loop_component_start_time() - this->reject_deadline_ms_) >= 0) {
        this->reject_socket_.reset();
      }
      return;
    }
    // The peer is gone or the socket failed: nothing left to send.
    this->reject_socket_.reset();
    return;
  }
  // All queued: shutdown(SHUT_WR) puts the FIN behind the text, which a plain close()
  // would replace with a reset over any byte the peer sent that we never read.
  this->reject_socket_->shutdown(SHUT_WR);
  this->reject_socket_.reset();
}

void TcpListener::log_rejected_() {
  const uint32_t now = App.get_loop_component_start_time();
  if (this->last_reject_log_ms_ == 0 || now - this->last_reject_log_ms_ >= REJECT_LOG_INTERVAL_MS) {
    this->last_reject_log_ms_ = now;
    ESP_LOGW(this->tag_, "Rejected a second peer");
  }
}
#endif  // USE_SOCKET_TCP_LISTENER_REJECT

void TcpListener::try_listen_(TcpClientLinkBase &link, uint8_t backlog) {
  this->listen_ = socket_ip_loop_monitored(SOCK_STREAM, IPPROTO_TCP);
  int err = errno;
  if (this->listen_ != nullptr) {
    int yes = 1;
    this->listen_->setsockopt(SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_storage local;
    socklen_t local_len = set_sockaddr_any(reinterpret_cast<struct sockaddr *>(&local), sizeof(local), link.port());
    // A blocking listener would stall loop() inside accept(), so its
    // setblocking result is part of the success condition.
    if (this->listen_->setblocking(false) == 0 && local_len != 0 &&
        this->listen_->bind(reinterpret_cast<struct sockaddr *>(&local), local_len) == 0 &&
        this->listen_->listen(backlog) == 0) {
      ESP_LOGI(this->tag_, "Listening on %u", link.port());
      return;
    }
    // Captured before reset(); the close inside can overwrite errno.
    err = errno;
    this->listen_.reset();
  }
  ESP_LOGW(this->tag_, "Listen on %u failed: %d", link.port(), err);
  link.note_attempt();
}

std::unique_ptr<Socket> TcpListener::accept(TcpClientLinkBase &link, bool log) {
  if (this->listen_ == nullptr) {
    return nullptr;
  }
  struct sockaddr_storage peer{};
  socklen_t peer_len = sizeof(peer);
  auto client = this->listen_->accept_loop_monitored(reinterpret_cast<struct sockaddr *>(&peer), &peer_len);
  if (client == nullptr) {
    // Out of sockets or memory, or a reset/signal on that connection: try again next loop. lwIP reports a
    // connection reset before it was accepted as ENOTCONN.
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNABORTED || errno == ENOTCONN || errno == EINTR ||
        errno == ENFILE || errno == EMFILE || errno == ENOBUFS || errno == ENOMEM) {
      return nullptr;
    }
    // Rebuild the listener after the backoff instead of spinning on it.
    int err = errno;
    this->listen_.reset();
    ESP_LOGW(this->tag_, "Accept failed: %d", err);
    link.note_attempt();
    return nullptr;
  }
  const auto *sa = reinterpret_cast<const struct sockaddr *>(&peer);
#ifdef USE_SOCKET_IPV4_ALLOW
  if (!this->allow_.admit(sa, peer_len, this->tag_, App.get_loop_component_start_time())) {
    return nullptr;
  }
#endif
  if (log) {
    char text[SOCKADDR_STR_LEN];
    format_sockaddr_to(sa, peer_len, std::span<char, SOCKADDR_STR_LEN>(text));
    ESP_LOGI(this->tag_, "Client connected from %s", text);
  }
  return client;
}

void TcpListener::dump_config() const {
#ifdef USE_SOCKET_IPV4_ALLOW
  this->allow_.dump_config(this->tag_);
#endif
}

}  // namespace esphome::socket

#endif
