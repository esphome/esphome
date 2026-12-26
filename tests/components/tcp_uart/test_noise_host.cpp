#include <gtest/gtest.h>

#include <cmath>
#include <fcntl.h>
#include <csignal>
#include <cstring>
#include <memory>
#include <vector>
#include <sys/socket.h>

#include "common.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/tcp_uart/tcp_uart.h"
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
#include <unistd.h>
#include <cstdlib>
#include <filesystem>
#include <string>
#include "esphome/core/preferences.h"
#ifdef USE_HOST
#include "esphome/components/host/preferences.h"
#endif
#endif

#if defined(USE_HOST) && defined(USE_NOISE_STREAM)

namespace esphome::tcp_uart::testing {

static const uint8_t KEY[32] = {1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,
                                17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
static const uint8_t OTHER_KEY[32] = {32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17,
                                      16, 15, 14, 13, 12, 11, 10, 9,  8,  7,  6,  5,  4,  3,  2,  1};

class NoiseUart : public TcpUart {
 public:
  // key: the key from yaml, or the preference hash of a key set at runtime
  template<typename Key> NoiseUart(Key key, bool initiator) : stream_("noise_test", key, initiator) {
    this->set_host("peer");
    this->set_port(1);
    this->link_.begin("noise_test");
    this->set_noise_stream(&this->stream_);
    this->set_connected_binary_sensor(&this->connected_);
    this->set_disconnects_sensor(&this->disconnects_);
  }
  Link &link() { return this->link_; }

  noise::NoiseStream stream_;
  binary_sensor::BinarySensor connected_;
  sensor::Sensor disconnects_;
};

class TcpUartNoise : public ::testing::Test {
 protected:
  void SetUp() override { signal(SIGPIPE, SIG_IGN); }
  void TearDown() override {
    this->client_.link().close();
    this->server_.link().close();
    this->stranger_.link().close();
  }
  /// Opens TCP between client_ and server; the session is not up yet.
  void pair_(NoiseUart &server) { this->pair_(this->client_, server); }
  void pair_(NoiseUart &client, NoiseUart &server) {
    int peer_fd;
    ASSERT_NO_FATAL_FAILURE(adopt_socket_pair(client.link(), &peer_fd));
    server.link().adopt(std::make_unique<socket::Socket>(peer_fd));
  }
  void loops_(NoiseUart &server, int count) {
    for (int i = 0; i < count; i++) {
      this->client_.loop();
      server.loop();
    }
  }
  /// Pairs client_ with server and runs five loops; true once both ends are connected.
  bool connect_(NoiseUart &server) {
    this->pair_(server);
    this->loops_(server, 5);
    return this->client_.is_connected() && server.is_connected();
  }

  NoiseUart client_{KEY, true};
  NoiseUart server_{KEY, false};
  // A server that holds another key
  NoiseUart stranger_{OTHER_KEY, false};
};

TEST_F(TcpUartNoise, ConnectedOnlyOnceTheSessionIsSecure) {
  this->pair_(this->server_);
  EXPECT_FALSE(this->client_.is_connected());
  EXPECT_EQ(this->client_.available_for_write(), 0u);
  const uint8_t early[] = {0x42};
  this->client_.write_array(early, sizeof(early));
  EXPECT_EQ(this->client_.flush(), uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED);

  this->loops_(this->server_, 5);
  ASSERT_TRUE(this->client_.is_connected());
  ASSERT_TRUE(this->server_.is_connected());
  EXPECT_TRUE(this->client_.connected_.state);
  EXPECT_TRUE(this->server_.connected_.state);
  EXPECT_GT(this->client_.available_for_write(), 0u);
}

TEST_F(TcpUartNoise, BytesCrossInBothDirections) {
  ASSERT_TRUE(this->connect_(this->server_));

  const uint8_t request[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x02, 0xC4, 0x0B};
  this->client_.write_array(request, sizeof(request));
  EXPECT_EQ(this->client_.flush(), uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS);
  this->loops_(this->server_, 2);
  ASSERT_EQ(this->server_.available(), sizeof(request));
  uint8_t got[sizeof(request)];
  ASSERT_TRUE(this->server_.read_array(got, sizeof(got)));
  EXPECT_EQ(std::memcmp(got, request, sizeof(request)), 0);

  const uint8_t answer[] = {0x01, 0x03, 0x04, 0x00, 0x0A, 0x00, 0x0B};
  this->server_.write_array(answer, sizeof(answer));
  this->loops_(this->server_, 2);
  ASSERT_EQ(this->client_.available(), sizeof(answer));
  uint8_t back[sizeof(answer)];
  ASSERT_TRUE(this->client_.read_array(back, sizeof(back)));
  EXPECT_EQ(std::memcmp(back, answer, sizeof(answer)), 0);
}

TEST_F(TcpUartNoise, WrongKeyNeverConnects) {
  EXPECT_FALSE(this->connect_(this->stranger_));
  // Never up, so no session ended
  EXPECT_FALSE(this->client_.connected_.state);
  EXPECT_TRUE(std::isnan(this->client_.disconnects_.state));
}

TEST_F(TcpUartNoise, ADropEndsTheSession) {
  ASSERT_TRUE(this->connect_(this->server_));
  this->client_.link().close();
  this->loops_(this->server_, 3);
  EXPECT_FALSE(this->server_.is_connected());
  EXPECT_FALSE(this->server_.connected_.state);
  EXPECT_FLOAT_EQ(this->server_.disconnects_.state, 1);
}

#ifdef USE_NOISE_STREAM_RUNTIME_KEY
// KEY in base64
static const std::string KEY_B64 = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA=";

// keyless_ takes its key at runtime and saves it in the host preferences of a fresh directory.
class TcpUartKey : public TcpUartNoise {
 protected:
  void SetUp() override {
    TcpUartNoise::SetUp();
    static bool prefs_ready = false;
    if (!prefs_ready) {
      // The host backend reads its file once, so no key saved by an earlier run is found
      std::string dir = (std::filesystem::temp_directory_path() / "tcp-uart-key-XXXXXX").string();
      ASSERT_NE(mkdtemp(dir.data()), nullptr);
      setenv("ESPHOME_PREFDIR", dir.c_str(), 1);
      host::setup_preferences();
      prefs_ready = true;
    }
    global_preferences->reset();
    this->keyless_.setup();
  }
  void TearDown() override {
    this->keyless_.link().close();
    global_preferences->reset();
    TcpUartNoise::TearDown();
  }

  // A server without a key in yaml
  NoiseUart keyless_{uint32_t{2}, false};
};

TEST_F(TcpUartKey, ClosedUntilAKeyIsSet) {
  // The loop stays off, so the link never opens
  EXPECT_TRUE(this->keyless_.is_idle());
  EXPECT_FALSE(this->keyless_.is_connected());
  EXPECT_EQ(this->keyless_.available_for_write(), 0u);
  // A refused key changes nothing
  this->keyless_.set_encryption_key("AAECAw==");
  EXPECT_TRUE(this->keyless_.is_idle());

  this->keyless_.set_encryption_key(KEY_B64);
  EXPECT_TRUE(this->keyless_.is_in_loop_state());
  EXPECT_TRUE(this->connect_(this->keyless_));
  EXPECT_TRUE(this->keyless_.connected_.state);
}

TEST_F(TcpUartKey, TheKeyOutlivesARestart) {
  this->keyless_.set_encryption_key(KEY_B64);
  NoiseUart restarted{uint32_t{2}, false};
  restarted.setup();
  EXPECT_FALSE(restarted.is_idle());
}
#endif
TEST_F(TcpUartNoise, RoomForWriteCountsEveryFrameTheWriteFills) {
  ASSERT_TRUE(this->connect_(this->server_));
  // An empty 1 KiB buffer takes two full frames and the start of a third, not just one frame
  const size_t room = this->client_.available_for_write();
  EXPECT_EQ(room, 967u);
  const std::vector<uint8_t> data(room, 0x5A);
  this->client_.write_array(data.data(), data.size());
  EXPECT_EQ(this->client_.available_for_write(), 0u);
}

TEST_F(TcpUartNoise, ACloseTurnDuringTheHandshakeStartsTheNextClientFresh) {
  NoiseUart next(KEY, true);
  this->pair_(this->server_);
  // The server answered the first client's handshake and waits for its Hello
  this->client_.loop();
  this->server_.loop();
  ASSERT_FALSE(this->server_.is_connected());
  this->server_.close_turn();
  // The next client connects before the server's next loop pass
  this->pair_(next, this->server_);
  for (int i = 0; i < 5; i++) {
    next.loop();
    this->server_.loop();
  }
  EXPECT_TRUE(next.is_connected());
  EXPECT_TRUE(this->server_.is_connected());
  next.link().close();
}

// The loop clock sits behind millis(): the handshake's own scope pulls a loop start that is ahead of it back.
static uint32_t clock_base() {
  static const uint32_t base = millis() - (1u << 24);
  return base;
}
static void at(uint32_t ms) { set_loop_clock(clock_base() + ms); }

TEST_F(TcpUartNoise, NoConnectionStartsWhileAFailedHandshakeHolds) {
  uint16_t port = 0;
  ASSERT_NO_FATAL_FAILURE(find_free_port(&port));
  int listener = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(listener, 0);
  struct sockaddr_in addr = loopback(port);
  ASSERT_EQ(::bind(listener, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)), 0);
  ASSERT_EQ(::listen(listener, 64), 0);
  ASSERT_EQ(::fcntl(listener, F_SETFL, O_NONBLOCK), 0);
  // Shorter than a loop pass: the link would connect in every pass
  this->client_.set_host("127.0.0.1");
  this->client_.set_port(port);
  this->client_.set_reconnect_interval(0);

  // Each failed handshake doubles the hold, from 1 ms
  uint32_t now = 1000;
  for (int i = 0; i < 12; i++) {
    at(now);
    // The previous connection and its session end before the next one starts
    this->client_.link().close();
    this->client_.loop();
    this->pair_(this->stranger_);
    this->loops_(this->stranger_, 5);
    now += 5000;
  }
  ASSERT_FALSE(this->client_.link().connected());
  // The last failure's hold is about 2 s; drop what the passes before it connected
  at(now - 5000 + 100);
  int fd;
  while ((fd = ::accept(listener, nullptr, nullptr)) >= 0) {
    ::close(fd);
  }
  this->client_.link().close();
  for (int i = 0; i < 20; i++) {
    this->client_.loop();
  }
  int accepted = 0;
  while ((fd = ::accept(listener, nullptr, nullptr)) >= 0) {
    ::close(fd);
    accepted++;
  }
  ::close(listener);
  EXPECT_EQ(accepted, 0);
}

}  // namespace esphome::tcp_uart::testing

#endif
