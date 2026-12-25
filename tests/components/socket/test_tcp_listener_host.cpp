#include <gtest/gtest.h>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include "esphome/components/socket/tcp_listener.h"
#include "esphome/core/application.h"

#ifdef USE_HOST

// Host only: ESP-IDF has no poll.h.
#include <poll.h>

namespace esphome::socket::testing {

// A loopback port nothing listens on, found by binding port 0 and closing the socket again.
uint16_t free_loopback_port() {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t len = sizeof(addr);
  EXPECT_EQ(::bind(fd, reinterpret_cast<struct sockaddr *>(&addr), len), 0);
  EXPECT_EQ(::getsockname(fd, reinterpret_cast<struct sockaddr *>(&addr), &len), 0);
  ::close(fd);
  return ntohs(addr.sin_port);
}

class ListenerUnderTest : public TcpListener {
 public:
  ListenSocket &listen_socket() { return this->listen_; }
  bool listening() const { return this->listen_.is_open(); }
};

class TcpListenerAccept : public ::testing::Test {
 protected:
  void SetUp() override {
    this->link_.set_port(1);
    this->link_.begin("listener_test");
    this->listener_.begin("listener_test");
  }
  void TearDown() override {
    this->listener_.close();
    this->link_.close();
    if (this->client_fd_ >= 0) {
      ::close(this->client_fd_);
    }
  }
  // A non-blocking IPv4 listener on a free loopback port; returns the port.
  uint16_t listen_on_loopback() {
    auto &sock = this->listener_.listen_socket();
    EXPECT_TRUE(sock.open(AF_INET, SOCK_STREAM, 0, false));
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    EXPECT_EQ(sock.bind(reinterpret_cast<struct sockaddr *>(&addr), len), 0);
    EXPECT_EQ(sock.listen(1), 0);
    EXPECT_EQ(sock.getsockname(reinterpret_cast<struct sockaddr *>(&addr), &len), 0);
    EXPECT_EQ(sock.setblocking(false), 0);
    return ntohs(addr.sin_port);
  }
  // A blocking connect to the loopback listener; it completes into the backlog.
  void connect_client(uint16_t port) {
    this->client_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(this->client_fd_, 0);
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    ASSERT_EQ(::connect(this->client_fd_, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)), 0);
    // The stack may queue the connection for accept() a moment after connect() returns.
    struct pollfd pfd{this->listener_.listen_socket().get_fd(), POLLIN, 0};
    ASSERT_EQ(::poll(&pfd, 1, 1000), 1);
  }

  // One accept() while no descriptor is free, which fails with EMFILE.
  void accept_without_free_descriptor() {
    // A limit at the lowest free number leaves none for accept().
    struct rlimit saved{};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &saved), 0);
    const int lowest_free = ::dup(this->client_fd_);
    ::close(lowest_free);
    struct rlimit full = saved;
    full.rlim_cur = lowest_free;
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &full), 0);
    EXPECT_EQ(this->listener_.accept(this->link_), nullptr);
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &saved), 0);
  }

  TcpClientLink link_;
  ListenerUnderTest listener_;
  int client_fd_{-1};
};

TEST_F(TcpListenerAccept, PollListenWaitsOutTheBackoff) {
  this->link_.note_attempt();
  EXPECT_FALSE(this->listener_.poll_listen(this->link_));
  EXPECT_FALSE(this->listener_.listening());
}

TEST_F(TcpListenerAccept, AcceptHandsOverTheSocketWithoutALink) {
  this->connect_client(this->listen_on_loopback());
  EXPECT_NE(this->listener_.accept(this->link_), nullptr);
  // The caller decides which link takes it.
  EXPECT_FALSE(this->link_.connected());
  EXPECT_TRUE(this->listener_.listening());
}

TEST_F(TcpListenerAccept, TwoClientsGoIntoTwoLinks) {
  uint16_t port = this->listen_on_loopback();
  this->connect_client(port);
  int first_fd = this->client_fd_;
  this->link_.adopt(this->listener_.accept(this->link_));
  this->connect_client(port);
  TcpClientLink second;
  second.begin("listener_test");
  second.adopt(this->listener_.accept(this->link_));
  EXPECT_TRUE(this->link_.connected());
  EXPECT_TRUE(second.connected());
  second.close();
  ::close(first_fd);
}

TEST_F(TcpListenerAccept, PollLeavesASecondClientWaitingWhileTheLinkIsUp) {
  uint16_t port = this->listen_on_loopback();
  this->connect_client(port);
  int first_fd = this->client_fd_;
  this->listener_.poll(this->link_, true);
  ASSERT_TRUE(this->link_.connected());
  this->connect_client(port);
  this->listener_.poll(this->link_, true);
  // Not accepted by poll(), so it is still there for the next accept().
  EXPECT_NE(this->listener_.accept(this->link_), nullptr);
  ::close(first_fd);
}

TEST_F(TcpListenerAccept, AcceptErrorRebuildsAfterTheBackoff) {
  // accept() on a descriptor that is not a socket fails with ENOTSOCK, which no retry fixes.
  this->listen_on_loopback();
  int not_a_socket = ::open("/dev/null", O_RDONLY);
  ASSERT_GE(not_a_socket, 0);
  const int listen_fd = this->listener_.listen_socket().get_fd();
  ASSERT_EQ(::dup2(not_a_socket, listen_fd), listen_fd);
  ::close(not_a_socket);
  EXPECT_EQ(this->listener_.accept(this->link_), nullptr);
  EXPECT_FALSE(this->listener_.listening());
  EXPECT_TRUE(this->link_.in_backoff());
  // No new listen socket until the backoff has passed.
  this->listener_.poll(this->link_, true);
  EXPECT_FALSE(this->listener_.listening());
  // After it, poll() opens the listener again in place.
  const uint16_t port = free_loopback_port();
  this->link_.set_port(port);
  {
    LoopBlockingGuard clock(nullptr, LOG_STR("test"),
                            App.get_loop_component_start_time() + this->link_.reconnect_interval());
  }
  this->listener_.poll(this->link_, true);
  ASSERT_TRUE(this->listener_.listening());
  this->connect_client(port);
  // The reopened socket is loop monitored, so ready() waits for a main loop select this test does not run.
  EXPECT_NE(this->listener_.accept(this->link_), nullptr);
}

TEST_F(TcpListenerAccept, AcceptWithoutAFreeDescriptorKeepsListening) {
  const uint16_t port = this->listen_on_loopback();
  this->connect_client(port);
  this->accept_without_free_descriptor();
  ASSERT_TRUE(this->listener_.listening());
  EXPECT_FALSE(this->link_.in_backoff());
  // The next client gets in without waiting for a backoff.
  ::close(this->client_fd_);
  this->connect_client(port);
  EXPECT_NE(this->listener_.accept(this->link_), nullptr);
}

TEST_F(TcpListenerAccept, AcceptWithoutAListenSocketReturnsNothing) {
  EXPECT_EQ(this->listener_.accept(this->link_), nullptr);
  EXPECT_FALSE(this->link_.in_backoff());
}

TEST_F(TcpListenerAccept, NothingPendingKeepsTheListener) {
  this->listen_on_loopback();
  EXPECT_EQ(this->listener_.accept(this->link_), nullptr);
  EXPECT_TRUE(this->listener_.listening());
  EXPECT_FALSE(this->link_.connected());
  EXPECT_FALSE(this->link_.in_backoff());
}

TEST_F(TcpListenerAccept, AcceptedClientIsAdopted) {
  this->connect_client(this->listen_on_loopback());
  this->listener_.poll(this->link_, true);
  EXPECT_TRUE(this->link_.connected());
  EXPECT_TRUE(this->listener_.listening());
}

#ifdef USE_SOCKET_IPV4_ALLOW
TEST_F(TcpListenerAccept, PeerOutsideTheAllowListIsClosed) {
  static const Ipv4AllowEntry ONLY_TEN[] = {{htonl(0x0A000000), htonl(0xFF000000)}};
  this->listener_.set_allow(ONLY_TEN, 1);
  this->connect_client(this->listen_on_loopback());
  EXPECT_EQ(this->listener_.accept(this->link_), nullptr);
  EXPECT_FALSE(this->link_.connected());
  EXPECT_TRUE(this->listener_.listening());
  EXPECT_FALSE(this->link_.in_backoff());
  // The peer sees the close.
  struct pollfd pfd{this->client_fd_, POLLIN, 0};
  ASSERT_EQ(::poll(&pfd, 1, 1000), 1);
  char b;
  EXPECT_EQ(::read(this->client_fd_, &b, 1), 0);
}

TEST_F(TcpListenerAccept, PeerInsideTheAllowListIsAdopted) {
  static const Ipv4AllowEntry LOOPBACK_ONLY[] = {{htonl(INADDR_LOOPBACK), htonl(0xFFFFFFFF)}};
  this->listener_.set_allow(LOOPBACK_ONLY, 1);
  this->connect_client(this->listen_on_loopback());
  this->listener_.poll(this->link_, true);
  EXPECT_TRUE(this->link_.connected());
}
#endif

}  // namespace esphome::socket::testing

#endif
