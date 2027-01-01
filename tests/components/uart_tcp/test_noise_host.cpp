#include <gtest/gtest.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <memory>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "common.h"
#include "esphome/components/uart_tcp/uart_tcp.h"
#include "esphome/core/application.h"
#include "esphome/core/wake.h"

#if defined(USE_HOST) && defined(USE_NOISE_STREAM)

namespace esphome::uart_tcp::testing {

static const uint8_t KEY[32] = {7, 6, 5,  4,  3,  2,  1,  0,  9,  8,  7,  6,  5,  4,  3,  2,
                                1, 0, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24};

// The bridge dials a loopback listener the test owns; the test's stream answers.
class UartTcpNoise : public ::testing::Test {
 protected:
  void SetUp() override {
    signal(SIGPIPE, SIG_IGN);
    App.set_loop_interval(16);
    // About 180 bytes per 16 ms pass, so a few hundred bytes reach the UART in a few passes
    this->uart_.set_baud_rate(115200);
    this->bridge_.set_uart_parent(&this->uart_);
    this->bridge_.set_host("127.0.0.1");
    this->bridge_.set_port(listen_on_loopback(this->listen_fd_));
    this->bridge_.set_reconnect_interval(0);
    this->bridge_.set_noise_stream(&this->bridge_stream_);
    this->bridge_.set_connected_binary_sensor(&this->sensor_);
    this->tick(0);
    this->bridge_.setup();
    this->peer_.begin("peer");
  }
  void TearDown() override {
    this->bridge_.on_shutdown();
    this->peer_.close();
    ::close(this->listen_fd_);
  }
  void tick(uint32_t elapsed_ms) {
    // The handshake's scope may have moved the loop start forward by the real time it took
    const uint32_t current = App.get_loop_component_start_time();
    if (current - this->now_ < 1000) {
      this->now_ = current;
    }
    this->now_ += elapsed_ms;
    LoopBlockingGuard dispatch{nullptr, nullptr, this->now_};
  }
  // One main loop pass for the bridge, then the test's end.
  void pass() {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));  // loopback needs a moment
    internal::wakeable_delay(0);                                // marks readable sockets
    this->tick(16);
    this->bridge_.loop();
    if (!this->peer_.connected()) {
      int fd = ::accept(this->listen_fd_, nullptr, nullptr);
      if (fd >= 0)
        this->peer_.adopt(std::make_unique<socket::Socket>(fd));
    }
    this->peer_stream_.up(this->peer_);
    this->peer_stream_.flush(this->peer_);
  }
  void connect() {
    for (int i = 0; i < 50 && !this->sensor_.state; i++)
      this->pass();
    ASSERT_TRUE(this->sensor_.state);
    ASSERT_TRUE(this->peer_stream_.ready());
  }
  std::string receive(size_t count) {
    std::string out;
    for (int i = 0; i < 100 && out.size() < count; i++) {
      this->pass();
      uint8_t buf[256];
      ssize_t n = this->peer_stream_.read(this->peer_, buf, sizeof(buf));
      if (n > 0)
        out.append(reinterpret_cast<char *>(buf), static_cast<size_t>(n));
    }
    return out;
  }

  FakeUart uart_;
  noise::NoiseStream bridge_stream_{"uart_tcp", KEY, true};
  UartTcp bridge_;
  binary_sensor::BinarySensor sensor_;
  noise::NoiseStream peer_stream_{"peer", KEY, false};
  socket::TcpClientLink peer_;
  int listen_fd_{-1};
  // Behind millis(): the handshake's scope pulls a loop start that is ahead of it back
  uint32_t now_{millis() - (1u << 24)};
};

TEST_F(UartTcpNoise, CopiesBothWaysOverTheSession) {
  this->connect();
  std::string up(1000, 'u');
  this->uart_.rx.assign(up.begin(), up.end());
  EXPECT_EQ(this->receive(up.size()), up);

  std::string down(700, 'd');
  ASSERT_EQ(this->peer_stream_.queue(this->peer_, reinterpret_cast<const uint8_t *>(down.data()), down.size()),
            down.size());
  for (int i = 0; i < 100 && this->uart_.tx.size() < down.size(); i++)
    this->pass();
  EXPECT_EQ(std::string(this->uart_.tx.begin(), this->uart_.tx.end()), down);
}

TEST_F(UartTcpNoise, BytesFromTheHandshakeAreDropped) {
  // The peer answers the handshake in this pass; the bridge reads the answer in its next loop()
  for (int i = 0; i < 50 && !this->peer_stream_.ready(); i++)
    this->pass();
  ASSERT_TRUE(this->peer_stream_.ready());
  ASSERT_FALSE(this->sensor_.state);
  // TCP is up, the session is not yet
  this->uart_.rx.assign({'s', 't', 'a', 'l', 'e'});
  this->connect();
  EXPECT_TRUE(this->uart_.rx.empty());
  this->uart_.rx.assign({'l', 'i', 'v', 'e'});
  EXPECT_EQ(this->receive(4), "live");
}

// A peer with another key: every handshake fails. Each failure doubles the hold, from 1 ms,
// and a reconnect interval of 0 would connect in every pass.
TEST_F(UartTcpNoise, NoConnectionStartsWhileAFailedHandshakeHolds) {
  static const uint8_t OTHER_KEY[32] = {9};
  noise::NoiseStream wrong_peer{"wrong", OTHER_KEY, false};
  int held_passes = 0;
  int connects_while_held = 0;
  for (int i = 0; i < 400; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));  // loopback needs a moment
    internal::wakeable_delay(0);                                // marks readable sockets
    this->tick(16);
    bool held = this->bridge_stream_.holding();
    this->bridge_.loop();
    int fd;
    while ((fd = ::accept(this->listen_fd_, nullptr, nullptr)) >= 0) {
      if (held)
        connects_while_held++;
      if (!this->peer_.connected()) {
        this->peer_.adopt(std::make_unique<socket::Socket>(fd));
      } else {
        ::close(fd);
      }
    }
    held_passes += held ? 1 : 0;
    wrong_peer.up(this->peer_);
    wrong_peer.flush(this->peer_);
  }
  // The later holds last many passes
  EXPECT_GT(held_passes, 20);
  EXPECT_EQ(connects_while_held, 0);
}

}  // namespace esphome::uart_tcp::testing

#endif
