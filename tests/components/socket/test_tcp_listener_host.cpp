#include <string>
#include <gtest/gtest.h>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include "esphome/components/socket/tcp_listener.h"
#include "esphome/core/application.h"
#include "esphome/core/progmem.h"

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
  bool rejecting() const { return this->reject_socket_ != nullptr; }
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
    if (this->second_fd_ >= 0) {
      ::close(this->second_fd_);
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
  void connect_to(uint16_t port, int &fd) {
    fd = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(fd, 0);
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    ASSERT_EQ(::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)), 0);
    // The stack may queue the connection for accept() a moment after connect() returns.
    struct pollfd pfd{this->listener_.listen_socket().get_fd(), POLLIN, 0};
    ASSERT_EQ(::poll(&pfd, 1, 1000), 1);
  }
  void connect_client(uint16_t port) { this->connect_to(port, this->client_fd_); }
  // Drive poll() with a reject message until the listener has finished with the newcomer.
  // The message may need a couple of passes to drain, so a single poll is not enough.
  void poll_reject_until_done(ProgmemStr msg, int max_polls = 8) {
    for (int i = 0; i < max_polls && this->listener_.rejecting(); i++) {
      this->listener_.poll(this->link_, false, msg);
    }
  }
  // What the peer sends before the stack closes it, up to want bytes.
  std::string read_from(int fd, size_t want) {
    std::string out;
    while (out.size() < want) {
      struct pollfd pfd{fd, POLLIN, 0};
      if (::poll(&pfd, 1, 1000) != 1) {
        break;
      }
      char buf[64];
      const ssize_t got = ::read(fd, buf, sizeof(buf));
      if (got <= 0) {
        break;
      }
      out.append(buf, static_cast<size_t>(got));
    }
    return out;
  }
  // The peer sees the close as an end of stream.
  void expect_closed(int fd) {
    struct pollfd pfd{fd, POLLIN, 0};
    ASSERT_EQ(::poll(&pfd, 1, 1000), 1);
    char b;
    EXPECT_EQ(::read(fd, &b, 1), 0);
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
  int second_fd_{-1};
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

TEST_F(TcpListenerAccept, PeerWhileBusyGetsTheRejectTextAndIsClosed) {
  // The exact wording a caller hands to poll().
  static constexpr ProgmemStr BUSY_MSG = ESPHOME_F("Another client already connected - Bye Bye\n");
  const uint16_t port = this->listen_on_loopback();
  this->connect_client(port);
  this->link_.adopt(this->listener_.accept(this->link_));
  ASSERT_TRUE(this->link_.connected());
  this->connect_to(port, this->second_fd_);
  // No reject text means the newcomer stays in the backlog, as before.
  this->listener_.poll(this->link_, false);
  EXPECT_TRUE(this->link_.connected());
  EXPECT_FALSE(this->listener_.rejecting());
  // With it, the newcomer is accepted on its own socket, told, and hung up on.
  this->listener_.poll(this->link_, false, BUSY_MSG);
  this->poll_reject_until_done(BUSY_MSG);
  EXPECT_FALSE(this->listener_.rejecting());
  EXPECT_EQ(this->read_from(this->second_fd_, ESPHOME_strlen_P(BUSY_MSG)), BUSY_MSG);
  this->expect_closed(this->second_fd_);
  EXPECT_TRUE(this->listener_.listening());
  EXPECT_FALSE(this->link_.in_backoff());
  // The live peer is untouched and still receives.
  EXPECT_TRUE(this->link_.connected());
  const uint8_t hi[] = {'h', 'i'};
  this->link_.queue(hi, sizeof(hi));
  this->link_.flush_tx();
  EXPECT_EQ(this->read_from(this->client_fd_, 2), "hi");
}

TEST_F(TcpListenerAccept, PeerThatTalksFirstStillGetsTheTextAndAnEndOfStream) {
  static constexpr ProgmemStr BUSY_MSG = ESPHOME_F("Another client already connected - Bye Bye\n");
  const uint16_t port = this->listen_on_loopback();
  this->connect_client(port);
  this->link_.adopt(this->listener_.accept(this->link_));
  ASSERT_TRUE(this->link_.connected());
  this->connect_to(port, this->second_fd_);
  // The clients this message is for connect and start talking straight away.
  ASSERT_EQ(::write(this->second_fd_, "M110 N0\n", 8), 8);
  this->listener_.poll(this->link_, false, BUSY_MSG);
  this->poll_reject_until_done(BUSY_MSG);
  EXPECT_FALSE(this->listener_.rejecting());
  EXPECT_EQ(this->read_from(this->second_fd_, ESPHOME_strlen_P(BUSY_MSG)), BUSY_MSG);
  // The close is a FIN: an unread byte from the peer must not turn it into a reset.
  this->expect_closed(this->second_fd_);
}

TEST_F(TcpListenerAccept, ConstrainedWindowTalkFirstPeerStillGetsTheTextAndAnEndOfStream) {
  static constexpr ProgmemStr BUSY_MSG = ESPHOME_F("Another client already connected - Bye Bye\n");
  const uint16_t port = this->listen_on_loopback();
  this->connect_client(port);
  this->link_.adopt(this->listener_.accept(this->link_));
  ASSERT_TRUE(this->link_.connected());
  // Best effort at a small receive window: loopback clamps SO_RCVBUF to a minimum far above the
  // message, so a true partial write cannot be forced here. The value is the repeated-poll drain
  // path: a talk-first peer that is slow to read still gets the whole message and then a FIN.
  int small_rcvbuf = 1024;
  this->second_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(this->second_fd_, 0);
  ASSERT_EQ(::setsockopt(this->second_fd_, SOL_SOCKET, SO_RCVBUF, &small_rcvbuf, sizeof(small_rcvbuf)), 0);
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);
  ASSERT_EQ(::connect(this->second_fd_, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)), 0);
  struct pollfd pfd{this->listener_.listen_socket().get_fd(), POLLIN, 0};
  ASSERT_EQ(::poll(&pfd, 1, 1000), 1);
  // Talk first, then be slow to drain while the listener works through its polls.
  ASSERT_EQ(::write(this->second_fd_, "M110 N0\n", 8), 8);
  this->listener_.poll(this->link_, false, BUSY_MSG);
  this->poll_reject_until_done(BUSY_MSG);
  EXPECT_FALSE(this->listener_.rejecting());
  EXPECT_EQ(this->read_from(this->second_fd_, ESPHOME_strlen_P(BUSY_MSG)), BUSY_MSG);
  this->expect_closed(this->second_fd_);
}

TEST_F(TcpListenerAccept, HeldAcceptIsAdoptedOnceTheLinkDrops) {
  const uint16_t port = this->listen_on_loopback();
  this->connect_client(port);
  this->link_.adopt(this->listener_.accept(this->link_));
  ASSERT_TRUE(this->link_.connected());
  this->connect_to(port, this->second_fd_);
  // A caller holding its accept with nothing to tell the newcomer leaves it queued.
  this->listener_.poll(this->link_, false, nullptr);
  EXPECT_TRUE(this->link_.connected());
  // The held accept is what makes the next one adopt it once the peer is gone.
  this->link_.close();
  this->listener_.poll(this->link_, true);
  EXPECT_TRUE(this->link_.connected());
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
