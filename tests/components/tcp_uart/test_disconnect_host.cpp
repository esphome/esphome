#include <gtest/gtest.h>

#include <cmath>
#include <csignal>
#include <memory>
#include <sys/socket.h>
#include <unistd.h>

#include "common.h"
#include "esphome/components/sensor/sensor.h"

#ifdef USE_HOST

namespace esphome::tcp_uart::testing {

class TcpUartDisconnectUnderTest : public TcpUart {
 public:
  TcpUartDisconnectUnderTest() {
    this->set_host("peer");
    this->set_port(1);
    this->link_.begin("disconnect_test");
  }
  Link &link() { return this->link_; }
};

class TcpUartDisconnect : public ::testing::Test {
 protected:
  void SetUp() override {
    signal(SIGPIPE, SIG_IGN);
    this->uart_.set_disconnects_sensor(&this->disconnects_);
    this->connect_peer();
  }
  void TearDown() override {
    this->close_peer();
    this->uart_.link().close();
  }
  // Hands the UART a fresh session, as an accept or a reconnect would.
  void connect_peer() { adopt_socket_pair(this->uart_.link(), &this->peer_fd_); }
  void close_peer() {
    if (this->peer_fd_ >= 0) {
      ::close(this->peer_fd_);
      this->peer_fd_ = -1;
    }
  }
  void loops(int count) {
    for (int i = 0; i < count; i++) {
      this->uart_.loop();
    }
  }

  TcpUartDisconnectUnderTest uart_;
  sensor::Sensor disconnects_;
  int peer_fd_{-1};
};

TEST_F(TcpUartDisconnect, CountsTheFallingEdgeOnce) {
  this->uart_.loop();
  EXPECT_TRUE(this->uart_.is_connected());
  EXPECT_TRUE(std::isnan(this->disconnects_.state));

  this->uart_.link().close();
  this->uart_.loop();
  EXPECT_FALSE(this->uart_.is_connected());
  EXPECT_FLOAT_EQ(this->disconnects_.state, 1);

  this->uart_.loop();
  EXPECT_FLOAT_EQ(this->disconnects_.state, 1);
}

TEST_F(TcpUartDisconnect, CloseTurnDropsTheSession) {
  this->uart_.loop();
  ASSERT_TRUE(this->uart_.is_connected());
  this->uart_.close_turn();
  this->uart_.loop();
  EXPECT_FALSE(this->uart_.is_connected());
  EXPECT_FLOAT_EQ(this->disconnects_.state, 1);
}

TEST_F(TcpUartDisconnect, CloseTurnWaitsTheReconnectIntervalLikeADrop) {
  // The session has been open far longer than the reconnect interval.
  set_loop_clock(60000);
  this->uart_.loop();
  this->uart_.close_turn();
  EXPECT_TRUE(this->uart_.link().in_backoff());
}

TEST_F(TcpUartDisconnect, CloseTurnDropsTheUnreadBytes) {
  this->uart_.loop();
  send_bytes(this->peer_fd_, "BAD", 3);
  this->uart_.loop();
  ASSERT_EQ(this->uart_.available(), 3u);
  this->uart_.close_turn();
  this->uart_.loop();
  EXPECT_EQ(this->uart_.available(), 0u);
}

TEST_F(TcpUartDisconnect, CloseTurnAgainKeepsTheReconnectTime) {
  const uint32_t interval = this->uart_.link().reconnect_interval();
  set_loop_clock(60000);
  this->uart_.loop();
  this->uart_.close_turn();
  this->uart_.loop();
  // The link is already closed when the consumer calls again, just before the reconnect.
  set_loop_clock(60000 + interval - 1);
  this->uart_.close_turn();
  set_loop_clock(60000 + interval);
  EXPECT_FALSE(this->uart_.link().in_backoff());
}

TEST_F(TcpUartDisconnect, CountsACloseByThePeer) {
  this->loops(1);
  this->close_peer();
  // Read the EOF, then run the down edge, then idle.
  this->loops(3);
  EXPECT_FALSE(this->uart_.is_connected());
  EXPECT_FLOAT_EQ(this->disconnects_.state, 1);
}

TEST_F(TcpUartDisconnect, CountsEverySessionAfterAReconnect) {
  for (int session = 1; session <= 3; session++) {
    if (session > 1) {
      this->connect_peer();
    }
    this->loops(1);
    ASSERT_TRUE(this->uart_.is_connected());
    this->close_peer();
    this->loops(3);
    ASSERT_FALSE(this->uart_.is_connected());
    EXPECT_FLOAT_EQ(this->disconnects_.state, session);
  }
}

}  // namespace esphome::tcp_uart::testing

#endif
