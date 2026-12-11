#include <gtest/gtest.h>

#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "esphome/components/socket/socket.h"

#ifdef USE_HOST

#include <poll.h>

namespace esphome::socket::testing {

namespace {

// Binds sock to a free loopback port and listens; returns the port.
uint16_t listen_on_loopback(ListenSocket &sock) {
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof(addr);
  EXPECT_EQ(sock.bind(reinterpret_cast<struct sockaddr *>(&addr), len), 0);
  EXPECT_EQ(sock.listen(1), 0);
  EXPECT_EQ(sock.getsockname(reinterpret_cast<struct sockaddr *>(&addr), &len), 0);
  return ntohs(addr.sin_port);
}

// A blocking connect that completes into the listener's backlog; returns the client fd.
int connect_client(const ListenSocket &sock, uint16_t port) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  EXPECT_GE(fd, 0);
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);
  EXPECT_EQ(::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)), 0);
  // The stack may queue the connection for accept() a moment after connect() returns; bounded so a
  // failed connect fails the test instead of hanging it
  struct pollfd pfd{sock.get_fd(), POLLIN, 0};
  EXPECT_EQ(::poll(&pfd, 1, 1000), 1);
  return fd;
}

// Opens sock, listens on loopback and accepts one connection through it.
void open_listen_accept(ListenSocket &sock) {
  ASSERT_TRUE(sock.open(AF_INET, SOCK_STREAM, 0, false));
  ASSERT_TRUE(sock.is_open());
  ASSERT_EQ(sock.setblocking(false), 0);
  int client = connect_client(sock, listen_on_loopback(sock));
  struct sockaddr_storage peer{};
  socklen_t peer_len = sizeof(peer);
  auto accepted = sock.accept(reinterpret_cast<struct sockaddr *>(&peer), &peer_len);
  EXPECT_NE(accepted, nullptr);
  ::close(client);
}

}  // namespace

TEST(ListenSocketInPlace, StartsClosed) {
  ListenSocket sock;
  EXPECT_FALSE(sock.is_open());
  EXPECT_EQ(sock.get_fd(), -1);
  EXPECT_EQ(sock.close(), 0);  // closing a closed socket is a no-op
}

TEST(ListenSocketInPlace, ReopensAfterClose) {
  ListenSocket sock;
  open_listen_accept(sock);
  EXPECT_EQ(sock.close(), 0);
  EXPECT_FALSE(sock.is_open());
  // The same storage serves a new listener, as an owner does when it retries after an error
  open_listen_accept(sock);
}

TEST(ListenSocketInPlace, ReopenWithoutMonitoringDropsMonitoring) {
  ListenSocket sock;
  ASSERT_TRUE(sock.open(AF_INET, SOCK_STREAM, 0, true));
  EXPECT_EQ(sock.close(), 0);
  // Unmonitored sockets always read as ready; a flag left from the monitored open would read false
  ASSERT_TRUE(sock.open(AF_INET, SOCK_STREAM, 0, false));
  int client = connect_client(sock, listen_on_loopback(sock));
  EXPECT_TRUE(sock.ready());
  ::close(client);
}

TEST(ListenSocketInPlace, OpenClosesTheSocketItHolds) {
  ListenSocket sock;
  ASSERT_TRUE(sock.open(AF_INET, SOCK_STREAM, 0, false));
  int first = sock.get_fd();
  ASSERT_TRUE(sock.open(AF_INET, SOCK_STREAM, 0, false));
  // POSIX hands out the lowest free fd, so the new socket reuses the first one only if it was closed
  EXPECT_EQ(sock.get_fd(), first);
}

TEST(ListenSocketInPlace, FailedOpenStaysClosed) {
  ListenSocket sock;
  errno = 0;
  EXPECT_FALSE(sock.open(-1, SOCK_STREAM, 0, false));
  EXPECT_NE(errno, 0);
  EXPECT_FALSE(sock.is_open());
}

TEST(ListenSocketInPlace, DestructorClosesFd) {
  int fd;
  {
    ListenSocket sock;
    ASSERT_TRUE(sock.open(AF_INET, SOCK_STREAM, 0, false));
    fd = sock.get_fd();
    ASSERT_GE(fd, 0);
  }
  errno = 0;
  EXPECT_EQ(::fcntl(fd, F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
}

TEST(ListenSocketInPlace, FactoryStillOpens) {
  auto sock = socket_listen(AF_INET, SOCK_STREAM, 0);
  ASSERT_NE(sock, nullptr);
  EXPECT_TRUE(sock->is_open());
}

}  // namespace esphome::socket::testing

#endif  // USE_HOST
