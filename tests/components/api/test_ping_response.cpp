#ifdef USE_HOST
#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#include <csignal>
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
#include "esphome/core/application.h"

#include "common.h"

namespace esphome::api::testing {

// A ping that arrives while the send buffer is full, as it is while a voice assistant streams audio
class PingResponseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    int tcp_peer_fd;
    ASSERT_NO_FATAL_FAILURE(open_loopback_pair(this->device_fd_, tcp_peer_fd));
    this->conn_ = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(this->device_fd_), &this->server_);
    this->conn_->start();
    ::close(tcp_peer_fd);
    // start() needs TCP, but loopback TCP may deliver after the write returns and keeps draining a full buffer (macOS).
    // A Unix pair delivers within the write, so what is full stays full and what was sent can be read.
    int fds[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    this->peer_fd_ = fds[1];
    ASSERT_EQ(::dup2(fds[0], this->device_fd_), this->device_fd_);
    ::close(fds[0]);
    ASSERT_EQ(::fcntl(this->device_fd_, F_SETFL, O_NONBLOCK), 0);
    // Small buffers, so a few messages fill the connection like a stalled Wi-Fi link
    int size = 4096;
    ASSERT_EQ(::setsockopt(this->device_fd_, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)), 0);
    ASSERT_EQ(::setsockopt(this->peer_fd_, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size)), 0);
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
  void schedule_front_(uint16_t message_type) { this->conn_->schedule_message_front_(nullptr, message_type, 0); }
  size_t queued_pongs_() const {
    size_t n = 0;
    for (const auto &item : this->conn_->deferred_batch_.items) {
      if (item.message_type == PingResponse::MESSAGE_TYPE)
        n++;
    }
    return n;
  }
  // Whether the connection's next loop sends the batch, rather than waiting out batch_delay
  bool batch_due_() const {
    return App.get_loop_component_start_time() - this->conn_->deferred_batch_.batch_start_time >=
           this->server_.get_batch_delay();
  }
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

TEST_F(PingResponseTest, PingsWhileTheBufferIsFullShareOneAnswer) {
  ASSERT_NO_FATAL_FAILURE(this->fill_());
  // As many pings as a client that never reads could send; they must neither grow the batch nor close the connection
  for (int i = 0; i < 100; i++)
    this->receive_ping_();
  EXPECT_FALSE(this->removed_());
  EXPECT_EQ(this->queued_pongs_(), 1u);
  size_t pongs = 0;
  for (const auto &frame : this->drain_()) {
    if (frame.first == PingResponse::MESSAGE_TYPE)
      pongs++;
  }
  EXPECT_FALSE(this->removed_());
  EXPECT_EQ(pongs, 1u);
  // Once it is sent, the next ping is answered again
  this->receive_ping_();
  auto frames = this->drain_();
  EXPECT_EQ(frames, (std::vector<std::pair<uint16_t, size_t>>{{PingResponse::MESSAGE_TYPE, 0}}));
}

TEST_F(PingResponseTest, OneAnswerBehindTheKeepalivePing) {
  // The device's own keepalive ping, queued at the front after the answer, does not hide the answer already queued
  ASSERT_NO_FATAL_FAILURE(this->fill_());
  this->receive_ping_();
  this->schedule_front_(PingRequest::MESSAGE_TYPE);
  this->receive_ping_();
  EXPECT_EQ(this->queued_pongs_(), 1u);
}

TEST_F(PingResponseTest, QueuedAnswerWaitsOnlyForTheBufferNotForBatchDelay) {
  // A long batch_delay must not hold the answer past the client's ping timeout
  this->server_.set_batch_delay(60000);
  ASSERT_NO_FATAL_FAILURE(this->fill_());
  this->receive_ping_();
  EXPECT_TRUE(this->batch_starts_with_(PingResponse::MESSAGE_TYPE));
  EXPECT_TRUE(this->batch_due_());
}

TEST_F(PingResponseTest, APingOnAFailedSocketQueuesNothing) {
  // The write fails with EPIPE, a socket error and not a full buffer, so the connection closes and the answer is not
  // queued behind it
  std::signal(SIGPIPE, SIG_IGN);
  ASSERT_EQ(::shutdown(this->device_fd_, SHUT_WR), 0);
  this->receive_ping_();
  EXPECT_TRUE(this->removed_());
  EXPECT_TRUE(this->batch_empty_());
}

}  // namespace esphome::api::testing
#endif  // USE_HOST
