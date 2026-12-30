#include "esphome/core/defines.h"
#ifdef USE_HOST
#include <gtest/gtest.h>

#include <cerrno>
#include <sys/socket.h>
#include <unistd.h>

#include "api_test_peer.h"
#include "esphome/core/application.h"

namespace esphome::api::testing {

enum class Drop : uint8_t { DROP_FATAL_ERROR, DROP_DISCONNECT_REQUEST, DROP_DISCONNECT_RESPONSE, DROP_PEER_CLOSED };

struct ResetCase {
  const char *name;
  bool authenticated;
  Drop drop;
  bool reset;
};

// How the device closes a client it removes: a TCP reset for one dropped after login, else a graceful close
class ResetOnCloseTest : public ::testing::TestWithParam<ResetCase> {
 protected:
  void TearDown() override {
    if (this->peer_fd_ >= 0)
      ::close(this->peer_fd_);
    global_api_server = nullptr;
  }
  void close_peer_side_(APIConnection *conn) {
    ASSERT_EQ(::shutdown(this->peer_fd_, SHUT_WR), 0);
    for (int i = 0; i < 100 && !conn->is_marked_for_removal(); i++) {
      conn->loop();
      ::usleep(1000);
    }
  }
  // Reads what the device sent; then -1 with ECONNRESET for a reset, 0 for a graceful close, -1 with EAGAIN when the
  // socket is still open (nonblocking)
  ssize_t read_to_end_(int flags = 0) {
    char buf[256];
    ssize_t n;
    do {
      n = ::recv(this->peer_fd_, buf, sizeof(buf), flags);
    } while (n > 0);
    return n;
  }
  int peer_fd_{-1};
};

TEST_P(ResetOnCloseTest, ResetsOnlyAfterLoginOnError) {
  const ResetCase &param = GetParam();
  APIServer server;
  APIConnection *conn = APITestPeer::connect(server, true, false, &this->peer_fd_, param.authenticated);
  ASSERT_NE(conn, nullptr);
  switch (param.drop) {
    case Drop::DROP_FATAL_ERROR:
      conn->on_fatal_error();  // as for an unresponsive client or a failed write
      break;
    case Drop::DROP_DISCONNECT_REQUEST: {
      DisconnectRequest req;
      DisconnectResponse resp;
      conn->on_disconnect_request(req, resp);
      conn->loop();  // next_close removes the client on the next pass
      break;
    }
    case Drop::DROP_DISCONNECT_RESPONSE:
      conn->on_disconnect_response();
      break;
    case Drop::DROP_PEER_CLOSED:
      this->close_peer_side_(conn);
      break;
  }
  ASSERT_TRUE(conn->is_marked_for_removal());
  APITestPeer::remove(server, 0);

  const ssize_t n = this->read_to_end_();
  if (param.reset) {
    EXPECT_EQ(n, -1);
    EXPECT_EQ(errno, ECONNRESET);
  } else {
    EXPECT_EQ(n, 0);
  }
}

INSTANTIATE_TEST_SUITE_P(Drops, ResetOnCloseTest,
                         ::testing::Values(ResetCase{"FatalErrorAfterLogin", true, Drop::DROP_FATAL_ERROR, true},
                                           ResetCase{"FatalErrorBeforeLogin", false, Drop::DROP_FATAL_ERROR, false},
                                           ResetCase{"DisconnectRequest", true, Drop::DROP_DISCONNECT_REQUEST, false},
                                           ResetCase{"DisconnectResponse", true, Drop::DROP_DISCONNECT_RESPONSE, false},
                                           ResetCase{"PeerClosedBeforeLogin", false, Drop::DROP_PEER_CLOSED, false}),
                         [](const ::testing::TestParamInfo<ResetCase> &info) { return info.param.name; });

// A logged-in client that closed first is removed at once; its socket waits for ACKs, then is reset. The host socket
// cannot tell whether its data was acknowledged, so the full wait runs.
TEST_F(ResetOnCloseTest, PeerClosedSocketIsResetAfterTheDrain) {
  APIServer server;
  APIConnection *conn = APITestPeer::connect(server, true, false, &this->peer_fd_, true);
  ASSERT_NE(conn, nullptr);
  this->close_peer_side_(conn);
  ASSERT_TRUE(conn->is_marked_for_removal());
  const uint32_t removed_at = App.get_loop_component_start_time();
  APITestPeer::remove(server, 0);
  EXPECT_EQ(server.active_clients().begin(), server.active_clients().end());  // the slot is free while it drains

  EXPECT_TRUE(APITestPeer::drain(server, removed_at + APITestPeer::PEER_CLOSE_DRAIN_MS - 1));
  EXPECT_EQ(this->read_to_end_(MSG_DONTWAIT), -1);
  EXPECT_EQ(errno, EAGAIN);

  EXPECT_FALSE(APITestPeer::drain(server, removed_at + APITestPeer::PEER_CLOSE_DRAIN_MS));
  EXPECT_EQ(this->read_to_end_(), -1);
  EXPECT_EQ(errno, ECONNRESET);
}

// With both drain slots taken, a further client that closed first is reset at once
TEST_F(ResetOnCloseTest, PeerClosedIsResetWhenDrainSlotsAreFull) {
  APIServer server;
  int fds[3] = {-1, -1, -1};
  for (int &fd : fds) {
    APIConnection *conn = APITestPeer::connect(server, true, false, &fd, true);
    ASSERT_NE(conn, nullptr);
    ASSERT_EQ(::shutdown(fd, SHUT_WR), 0);
    for (int i = 0; i < 100 && !conn->is_marked_for_removal(); i++) {
      conn->loop();
      ::usleep(1000);
    }
    ASSERT_TRUE(conn->is_marked_for_removal());
    APITestPeer::remove(server, 0);
  }
  int resets = 0;
  for (int fd : fds) {
    this->peer_fd_ = fd;
    if (this->read_to_end_(MSG_DONTWAIT) == -1 && errno == ECONNRESET)
      resets++;
    ::close(fd);
  }
  this->peer_fd_ = -1;
  EXPECT_EQ(resets, 1);
}

// Shutdown and a lost network reset a draining socket at once
TEST_F(ResetOnCloseTest, ResetAllEndsTheDrain) {
  APIServer server;
  APIConnection *conn = APITestPeer::connect(server, true, false, &this->peer_fd_, true);
  ASSERT_NE(conn, nullptr);
  this->close_peer_side_(conn);
  APITestPeer::remove(server, 0);
  EXPECT_FALSE(APITestPeer::drain(server, App.get_loop_component_start_time(), true));
  EXPECT_EQ(this->read_to_end_(), -1);
  EXPECT_EQ(errno, ECONNRESET);
}

}  // namespace esphome::api::testing
#endif  // USE_HOST
