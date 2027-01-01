#include <gtest/gtest.h>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "esphome/components/socket/socket.h"
#include "esphome/core/wake.h"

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

TEST(SocketIpListenTcp, OpensANonBlockingListener) {
  ListenSocket sock;
  ASSERT_TRUE(socket_ip_listen_tcp(sock, 0, 1, TAG));
  EXPECT_NE(::fcntl(sock.get_fd(), F_GETFL, 0) & O_NONBLOCK, 0);
  // An unmonitored socket always reports ready, so not ready while idle proves it is in the wake loop
  internal::wakeable_delay(5);
  EXPECT_FALSE(sock.ready());
  // macOS cannot read SO_ACCEPTCONN, so prove it listens with a loopback connect.
  struct sockaddr_storage addr{};
  socklen_t len = sizeof(addr);
  ASSERT_EQ(sock.getsockname(reinterpret_cast<struct sockaddr *>(&addr), &len), 0);
  if (addr.ss_family == AF_INET6) {
    reinterpret_cast<struct sockaddr_in6 *>(&addr)->sin6_addr = in6addr_loopback;
  } else {
    reinterpret_cast<struct sockaddr_in *>(&addr)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  }
  int client = ::socket(addr.ss_family, SOCK_STREAM, 0);
  ASSERT_GE(client, 0);
  EXPECT_EQ(::connect(client, reinterpret_cast<struct sockaddr *>(&addr), len), 0);
  internal::wakeable_delay(50);
  EXPECT_TRUE(sock.ready());
  ::close(client);
}

TEST(SocketIpListenTcp, PortInUseFailsClosedAndRetrySucceeds) {
  ListenSocket first;
  ASSERT_TRUE(socket_ip_listen_tcp(first, 0, 1, TAG));
  const uint16_t port = local_port(first);
  const int free_fd = lowest_free_fd();
  ListenSocket second;
  for (int i = 0; i < 5; i++) {
    EXPECT_FALSE(socket_ip_listen_tcp(second, port, 1, TAG));
    // The failed socket is closed, which also drops its loop registration.
    EXPECT_FALSE(second.is_open());
    EXPECT_EQ(lowest_free_fd(), free_fd);
  }
  first.close();
  ASSERT_TRUE(socket_ip_listen_tcp(second, port, 1, TAG));
  EXPECT_EQ(local_port(second), port);
}

}  // namespace esphome::socket::testing

#endif  // USE_HOST
