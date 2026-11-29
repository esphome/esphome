#ifdef USE_HOST
#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/socket/socket.h"

namespace esphome::api::testing {

// Batches the three empty control messages and stores the {type, payload size} of each plaintext frame sent
class EmptyMessageBatchTest : public ::testing::TestWithParam<std::vector<uint16_t>> {
 protected:
  // Also after a setup ASSERT returns early, when the server is already gone
  void TearDown() override { global_api_server = nullptr; }

  // void so the setup checks can ASSERT: a failed connect would otherwise block in accept()
  void send_batch_(const std::vector<uint16_t> &types, std::vector<std::pair<uint16_t, size_t>> &frames) {
    APIServer server;
    // Loopback TCP, as the frame helper sets TCP options on its socket
    int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(listen_fd, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    ASSERT_EQ(::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), len), 0);
    ASSERT_EQ(::listen(listen_fd, 1), 0);
    ASSERT_EQ(::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &len), 0);
    int fds[2] = {-1, ::socket(AF_INET, SOCK_STREAM, 0)};
    ASSERT_GE(fds[1], 0);
    ASSERT_EQ(::connect(fds[1], reinterpret_cast<sockaddr *>(&addr), len), 0);
    fds[0] = ::accept(listen_fd, nullptr, nullptr);
    ASSERT_GE(fds[0], 0);
    ::close(listen_fd);
    APIConnection conn(std::make_unique<socket::Socket>(fds[0]), &server);
    conn.start();
    for (auto it = types.rbegin(); it != types.rend(); ++it)
      conn.schedule_message_front_(nullptr, *it, 0);
    conn.process_batch_();
    // A read may return part of the batch; each frame here is 3 bytes, so read until all have arrived
    uint8_t buf[64];
    const ssize_t want = static_cast<ssize_t>(3 * types.size());
    ssize_t got = 0;
    pollfd pfd{fds[1], POLLIN, 0};
    while (got < want && ::poll(&pfd, 1, 1000) > 0) {
      ssize_t n = ::recv(fds[1], buf + got, sizeof(buf) - got, MSG_DONTWAIT);
      if (n <= 0)
        break;
      got += n;
    }
    ::close(fds[1]);
    // Each frame is a zero byte, the payload size and the type; all fit in one byte here
    for (ssize_t i = 0; i + 3 <= got; i += 3 + buf[i + 1]) {
      EXPECT_EQ(buf[i], 0);
      frames.emplace_back(buf[i + 2], buf[i + 1]);
    }
  }
};

TEST_P(EmptyMessageBatchTest, EachFrameKeepsItsTypeWithAnEmptyPayload) {
  std::vector<std::pair<uint16_t, size_t>> expected;
  for (uint16_t type : GetParam())
    expected.emplace_back(type, 0);
  std::vector<std::pair<uint16_t, size_t>> frames;
  this->send_batch_(GetParam(), frames);
  EXPECT_EQ(frames, expected);
}

// One item takes the single message path, several the multi message path
INSTANTIATE_TEST_SUITE_P(Batches, EmptyMessageBatchTest,
                         ::testing::Values(std::vector<uint16_t>{PingRequest::MESSAGE_TYPE},
                                           std::vector<uint16_t>{PingRequest::MESSAGE_TYPE,
                                                                 DisconnectRequest::MESSAGE_TYPE,
                                                                 ListEntitiesDoneResponse::MESSAGE_TYPE}));

}  // namespace esphome::api::testing
#endif  // USE_HOST
