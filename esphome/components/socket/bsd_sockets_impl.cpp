#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "socket.h"

#ifdef USE_SOCKET_IMPL_BSD_SOCKETS

#include <cstring>
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#ifdef USE_HOST
#include "esphome/core/wake.h"
#endif

namespace esphome::socket {

#if defined(USE_ZEPHYR) && !defined(CONFIG_NET_TCP)
ESPHOME_LOG_TAG(TAG, "socket");
#endif

void BSDSocketImpl::attach_(int fd, bool monitor_loop) {
  this->fd_ = fd;
  if (this->fd_ < 0)
    return;
#ifdef USE_HOST
  // Release listening ports on OTA re-exec.
  int flags = ::fcntl(this->fd_, F_GETFD, 0);
  if (flags >= 0)
    ::fcntl(this->fd_, F_SETFD, flags | FD_CLOEXEC);
#endif
  // Guard structure matches socket_ready_fd(): non-HOST platforms (nRF52/OpenThread)
  // do not register fds with the esphome select loop, so monitor_loop is a no-op there.
  if (!monitor_loop)
    return;
#ifdef USE_LWIP_FAST_SELECT
  this->cached_sock_ = hook_fd_for_fast_select(this->fd_);
#elif defined(USE_HOST)
  this->loop_monitored_ = wake_register_fd(this->fd_);
#endif
}

BSDSocketImpl::~BSDSocketImpl() { this->close(); }

int BSDSocketImpl::close() {
  if (this->fd_ < 0) {
    // Already closed, or never opened.
    return 0;
  }
#ifdef USE_LWIP_FAST_SELECT
  // Null the cached lwip_sock pointer before closing. The underlying lwip slot can be
  // recycled for a new connection as soon as ::close() returns, so anything that might
  // dereference cached_sock_ post-close (e.g. setsockopt(TCP_NODELAY)) would otherwise
  // touch an unrelated socket's pcb. No per-socket callback unhook is needed —
  // all LwIP sockets share the same static event_callback.
  this->cached_sock_ = nullptr;
#elif defined(USE_HOST)
  if (this->loop_monitored_) {
    wake_unregister_fd(this->fd_);
    this->loop_monitored_ = false;  // a reopen without monitoring must not inherit it
  }
#endif
  int ret = ::close(this->fd_);
  this->fd_ = -1;  // Sentinel for "closed" — prevents double-close and makes use-after-close visible.
  return ret;
}

int BSDSocketImpl::setblocking(bool blocking) {
  int fl = ::fcntl(this->fd_, F_GETFL, 0);
  if (fl < 0) {
    return fl;
  }
  assign_bits(fl, O_NONBLOCK, !blocking);
  return ::fcntl(this->fd_, F_SETFL, fl);
}

size_t BSDSocketImpl::getpeername_to(std::span<char, SOCKADDR_STR_LEN> buf) {
  struct sockaddr_storage storage;
  socklen_t len = sizeof(storage);
  if (this->getpeername(reinterpret_cast<struct sockaddr *>(&storage), &len) != 0) {
    buf[0] = '\0';
    return 0;
  }
  return format_sockaddr_to(reinterpret_cast<struct sockaddr *>(&storage), len, buf);
}

size_t BSDSocketImpl::getsockname_to(std::span<char, SOCKADDR_STR_LEN> buf) {
  struct sockaddr_storage storage;
  socklen_t len = sizeof(storage);
  if (this->getsockname(reinterpret_cast<struct sockaddr *>(&storage), &len) != 0) {
    buf[0] = '\0';
    return 0;
  }
  return format_sockaddr_to(reinterpret_cast<struct sockaddr *>(&storage), len, buf);
}

bool BSDSocketImpl::open(int domain, int type, int protocol, bool monitor_loop) {
  this->close();  // an open socket would leak its fd
  int fd = ::socket(domain, type, protocol);
  if (fd == -1) {
#if defined(USE_ZEPHYR) && !defined(CONFIG_NET_TCP)
    static bool logged = false;
    if (type == SOCK_STREAM && !logged) {
      logged = true;
      ESP_LOGE(TAG, "TCP stack not built; the component must register its socket with socket.consume_sockets");
    }
#endif
    return false;
  }
  this->attach_(fd, monitor_loop);
  return true;
}

// Helper to create a socket with optional monitoring
static std::unique_ptr<BSDSocketImpl> create_socket(int domain, int type, int protocol, bool loop_monitored = false) {
  auto sock = make_unique<BSDSocketImpl>();
  if (!sock->open(domain, type, protocol, loop_monitored))
    return nullptr;
  return sock;
}

std::unique_ptr<Socket> socket(int domain, int type, int protocol) {
  return create_socket(domain, type, protocol, false);
}

std::unique_ptr<Socket> socket_loop_monitored(int domain, int type, int protocol) {
  return create_socket(domain, type, protocol, true);
}

}  // namespace esphome::socket

#endif  // USE_SOCKET_IMPL_BSD_SOCKETS
