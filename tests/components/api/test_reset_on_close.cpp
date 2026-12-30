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
      ASSERT_EQ(::shutdown(this->peer_fd_, SHUT_WR), 0);
      for (int i = 0; i < 100 && !conn->is_marked_for_removal(); i++) {
        conn->loop();
        ::usleep(1000);
      }
      break;
  }
  ASSERT_TRUE(conn->is_marked_for_removal());
  APITestPeer::remove(server, 0);

  // Whatever the device sent before closing is read first; then a reset gives ECONNRESET and a graceful close EOF
  char buf[256];
  ssize_t n;
  do {
    n = ::recv(this->peer_fd_, buf, sizeof(buf), 0);
  } while (n > 0);
  if (param.reset) {
    EXPECT_EQ(n, -1);
    EXPECT_EQ(errno, ECONNRESET);
  } else {
    EXPECT_EQ(n, 0);
  }
}

// A logged-in client that closed its side waits for its ACKs, then is reset if they do not come
TEST_F(ResetOnCloseTest, PeerClosedResetAfterDrainTimeout) {
  APIServer server;
  APIConnection *conn = APITestPeer::connect(server, true, false, &this->peer_fd_, true);
  ASSERT_NE(conn, nullptr);
  ASSERT_EQ(::shutdown(this->peer_fd_, SHUT_WR), 0);
  for (int i = 0; i < 100 && !conn->is_marked_for_removal(); i++) {
    conn->loop();
    ::usleep(1000);
  }
  ASSERT_TRUE(conn->is_marked_for_removal());
  // Started where ACKs can be checked; the host socket cannot tell, so start it here and the full wait runs
  APITestPeer::start_peer_close_drain(*conn);
  const uint32_t closed_at = App.get_loop_component_start_time();
  EXPECT_TRUE(conn->peer_close_draining(closed_at + APIConnection::PEER_CLOSE_DRAIN_MS - 1));
  EXPECT_FALSE(conn->peer_close_draining(closed_at + APIConnection::PEER_CLOSE_DRAIN_MS));
  APITestPeer::remove(server, 0);

  char buf[256];
  ssize_t n;
  do {
    n = ::recv(this->peer_fd_, buf, sizeof(buf), 0);
  } while (n > 0);
  EXPECT_EQ(n, -1);
  EXPECT_EQ(errno, ECONNRESET);
}

INSTANTIATE_TEST_SUITE_P(Drops, ResetOnCloseTest,
                         ::testing::Values(ResetCase{"FatalErrorAfterLogin", true, Drop::DROP_FATAL_ERROR, true},
                                           ResetCase{"FatalErrorBeforeLogin", false, Drop::DROP_FATAL_ERROR, false},
                                           ResetCase{"DisconnectRequest", true, Drop::DROP_DISCONNECT_REQUEST, false},
                                           ResetCase{"DisconnectResponse", true, Drop::DROP_DISCONNECT_RESPONSE, false},
                                           ResetCase{"PeerClosed", true, Drop::DROP_PEER_CLOSED, false}),
                         [](const ::testing::TestParamInfo<ResetCase> &info) { return info.param.name; });

}  // namespace esphome::api::testing
#endif  // USE_HOST
