#ifdef USE_HOST
#include <gtest/gtest.h>

#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/socket/socket.h"

#include "common.h"

namespace esphome::api::testing {

// A ping that arrives while the send buffer is full, as it is while a voice assistant streams audio
class PingResponseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(open_loopback_pair(this->device_fd_, this->peer_fd_));
    // Small buffers, so a few messages fill the connection like a stalled Wi-Fi link
    int size = 4096;
    ASSERT_EQ(::setsockopt(this->device_fd_, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)), 0);
    ASSERT_EQ(::setsockopt(this->peer_fd_, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size)), 0);
    this->conn_ = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(this->device_fd_), &this->server_);
    this->conn_->start();
  }
  void TearDown() override {
    this->conn_.reset();
    if (this->peer_fd_ >= 0)
      ::close(this->peer_fd_);
    global_api_server = nullptr;
  }

  // Sends until the connection refuses a message, so the overflow buffer holds the rest of the last one
  void fill_() {
    HelloResponse msg;
    msg.name = StringRef(this->name_);
    for (int i = 0; i < 10000; i++) {
      if (!this->conn_->send_message(msg))
        return;
    }
    FAIL() << "the connection never refused a message";
  }

  void receive_ping_() { this->conn_->read_message_(0, PingRequest::MESSAGE_TYPE, nullptr); }

  // Test bodies are subclasses, which friendship does not reach, so they read the connection through these
  bool removed_() const { return this->conn_->is_marked_for_removal(); }
  bool can_write_() const { return this->conn_->helper_->can_write_without_blocking(); }
  bool batch_empty_() const { return this->conn_->deferred_batch_.empty(); }
  bool batch_starts_with_(uint16_t message_type) const {
    return !this->conn_->deferred_batch_.empty() && this->conn_->deferred_batch_[0].message_type == message_type;
  }

  // Reads what arrives and lets the connection send what waits, until nothing is left; returns each frame's
  // {type, payload size}
  std::vector<std::pair<uint16_t, size_t>> drain_() {
    std::vector<uint8_t> received;
    uint8_t buf[1024];
    for (int i = 0; i < 10000; i++) {
      ssize_t n = ::recv(this->peer_fd_, buf, sizeof(buf), MSG_DONTWAIT);
      if (n > 0) {
        received.insert(received.end(), buf, buf + n);
        continue;
      }
      // A closed connection sends nothing more
      if (this->conn_->is_marked_for_removal() ||
          (this->conn_->deferred_batch_.empty() && this->conn_->helper_->can_write_without_blocking()))
        break;
      this->conn_->process_batch_();
      pollfd pfd{this->peer_fd_, POLLIN, 0};
      ::poll(&pfd, 1, 10);
    }
    // Each plaintext frame is a zero byte, the payload size and the type as varints, then the payload
    std::vector<std::pair<uint16_t, size_t>> frames;
    size_t at = 0;
    auto varint = [&](uint32_t &value) {
      value = 0;
      for (uint32_t shift = 0; at < received.size(); shift += 7) {
        uint8_t byte = received[at++];
        value |= static_cast<uint32_t>(byte & 0x7F) << shift;
        if (!(byte & 0x80))
          return true;
      }
      return false;
    };
    while (at < received.size()) {
      EXPECT_EQ(received[at], 0);
      at++;
      uint32_t size, type;
      if (!varint(size) || !varint(type) || at + size > received.size()) {
        ADD_FAILURE() << "a frame was cut short";
        break;
      }
      frames.emplace_back(type, size);
      at += size;
    }
    return frames;
  }

  APIServer server_;
  int device_fd_{-1};
  int peer_fd_{-1};
  std::unique_ptr<APIConnection> conn_;
  std::string name_ = std::string(200, 'n');
};

TEST_F(PingResponseTest, AnsweredAtOnceWhileTheBufferHasRoom) {
  this->receive_ping_();
  EXPECT_FALSE(this->removed_());
  EXPECT_TRUE(this->batch_empty_());
  auto frames = this->drain_();
  EXPECT_EQ(frames, (std::vector<std::pair<uint16_t, size_t>>{{PingResponse::MESSAGE_TYPE, 0}}));
}

TEST_F(PingResponseTest, QueuedWhileTheBufferIsFullAndSentWhenItDrains) {
  ASSERT_NO_FATAL_FAILURE(this->fill_());
  ASSERT_FALSE(this->can_write_());
  this->receive_ping_();
  // The client waits for the answer; a full buffer must delay it, not close the connection
  EXPECT_FALSE(this->removed_());
  EXPECT_TRUE(this->batch_starts_with_(PingResponse::MESSAGE_TYPE));
  auto frames = this->drain_();
  EXPECT_FALSE(this->removed_());
  ASSERT_GE(frames.size(), 2u);
  EXPECT_EQ(frames.back(), (std::pair<uint16_t, size_t>{PingResponse::MESSAGE_TYPE, 0}));
  for (size_t i = 0; i + 1 < frames.size(); i++)
    EXPECT_EQ(frames[i].first, HelloResponse::MESSAGE_TYPE);
}

TEST_F(PingResponseTest, EachPingWhileTheBufferIsFullGetsItsOwnAnswer) {
  ASSERT_NO_FATAL_FAILURE(this->fill_());
  this->receive_ping_();
  this->receive_ping_();
  EXPECT_FALSE(this->removed_());
  size_t pongs = 0;
  for (const auto &frame : this->drain_()) {
    if (frame.first == PingResponse::MESSAGE_TYPE)
      pongs++;
  }
  EXPECT_EQ(pongs, 2u);
}

}  // namespace esphome::api::testing
#endif  // USE_HOST
