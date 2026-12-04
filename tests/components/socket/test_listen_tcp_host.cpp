#include <gtest/gtest.h>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "esphome/components/socket/socket.h"

#ifdef USE_HOST

namespace esphome::socket::testing {

static constexpr const char *TAG = "listen_test";

// The descriptor a new socket would get; unchanged when nothing leaked.
static int lowest_free_fd() {
  int fd = ::dup(STDIN_FILENO);
  ::close(fd);
  return fd;
}

static uint16_t local_port(ListenSocket &sock) {
  struct sockaddr_storage addr{};
  socklen_t len = sizeof(addr);
  EXPECT_EQ(sock.getsockname(reinterpret_cast<struct sockaddr *>(&addr), &len), 0);
  return ntohs(addr.ss_family == AF_INET6 ? reinterpret_cast<struct sockaddr_in6 *>(&addr)->sin6_port
                                          : reinterpret_cast<struct sockaddr_in *>(&addr)->sin_port);
}

TEST(SocketIpListenTcp, ReturnsANonBlockingListener) {
  auto sock = socket_ip_listen_tcp(0, 1, TAG);
  ASSERT_NE(sock, nullptr);
  EXPECT_NE(::fcntl(sock->get_fd(), F_GETFL, 0) & O_NONBLOCK, 0);
  // macOS cannot read SO_ACCEPTCONN, so prove it listens with a loopback connect.
  struct sockaddr_storage addr{};
  socklen_t len = sizeof(addr);
  ASSERT_EQ(sock->getsockname(reinterpret_cast<struct sockaddr *>(&addr), &len), 0);
  if (addr.ss_family == AF_INET6) {
    reinterpret_cast<struct sockaddr_in6 *>(&addr)->sin6_addr = in6addr_loopback;
  } else {
    reinterpret_cast<struct sockaddr_in *>(&addr)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  }
  int client = ::socket(addr.ss_family, SOCK_STREAM, 0);
  ASSERT_GE(client, 0);
  EXPECT_EQ(::connect(client, reinterpret_cast<struct sockaddr *>(&addr), len), 0);
  ::close(client);
}

TEST(SocketIpListenTcp, PortInUseFailsWithoutLeakingAndRetrySucceeds) {
  auto first = socket_ip_listen_tcp(0, 1, TAG);
  ASSERT_NE(first, nullptr);
  const uint16_t port = local_port(*first);
  const int free_fd = lowest_free_fd();
  for (int i = 0; i < 5; i++) {
    EXPECT_EQ(socket_ip_listen_tcp(port, 1, TAG), nullptr);
    // The failed socket is closed, which also drops its loop registration.
    EXPECT_EQ(lowest_free_fd(), free_fd);
  }
  first.reset();
  auto retry = socket_ip_listen_tcp(port, 1, TAG);
  ASSERT_NE(retry, nullptr);
  EXPECT_EQ(local_port(*retry), port);
}

}  // namespace esphome::socket::testing

#endif  // USE_HOST
