#include <chrono>
#include <csignal>
#include <memory>
#include <thread>
#include <vector>

#include "common.h"
#include "esphome/components/uart/bridge/uart_bridge.h"
#include "esphome/core/wake.h"

#if defined(USE_HOST) && defined(USE_TCP_UART_MAX_CONNECTIONS)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace esphome::modbus_tcp_uart::testing {
namespace {

const uint8_t PDU[] = {0x03, 0x00, 0x00, 0x00, 0x01};

// The serial line behind a bridge: every write is recorded as one block.
class SerialLine : public uart::UARTComponent {
 public:
  SerialLine() { this->set_baud_rate(9600); }
  void write_array(const uint8_t *data, size_t len) override { this->writes.emplace_back(data, data + len); }
  bool peek_byte(uint8_t *data) override { return false; }
  bool read_array(uint8_t *data, size_t len) override { return len == 0; }
  size_t available() override { return 0; }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  bool is_connected() override { return true; }

  std::vector<std::vector<uint8_t>> writes;

 protected:
  void check_logger_conflict() override {}
};

class SharedPort : public tcp_uart::TcpUart {
 public:
  // Hands slot i one end of a local socket pair, as an accept would, and returns the client's end.
  int adopt_socket_pair(uint8_t i) {
    int fds[2];
    EXPECT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    this->slot_(i).adopt(std::make_unique<socket::Socket>(fds[0]));
    this->slot_edge_(i);
    return fds[1];
  }
};

// A server link on a port shared by clients A and B, with a 100 ms turn timeout and a 1 s reply timeout.
class ModbusTcpUartSharedPort : public ::testing::Test {
 protected:
  void SetUp() override {
    signal(SIGPIPE, SIG_IGN);
    this->at(1000);
    this->uart_.set_server(true);
    this->uart_.set_port(this->free_port_());
    this->uart_.set_max_connections(2);
    this->uart_.set_turn_timeout(100);
    this->uart_.setup();
    this->link_.set_reply_timeout(1000);
    this->link_.set_broadcast_wait(BROADCAST_TURNAROUND_MS);
    this->a_ = this->uart_.adopt_socket_pair(0);
    this->b_ = this->uart_.adopt_socket_pair(1);
  }
  void TearDown() override {
    ::close(this->a_);
    ::close(this->b_);
    this->uart_.on_shutdown();
  }

  static uint16_t free_port_() {
    int probe = ::socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(probe, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));
    socklen_t len = sizeof(addr);
    ::getsockname(probe, reinterpret_cast<struct sockaddr *>(&addr), &len);
    ::close(probe);
    return ntohs(addr.sin_port);
  }
  static void at(uint32_t ms) { LoopBlockingGuard{nullptr, nullptr, ms}; }
  // Main loop passes: select() marks the ready sockets, then tcp_uart and the link run.
  void passes(int count) {
    for (int i = 0; i < count; i++) {
      internal::wakeable_delay(5);
      this->uart_.loop();
      this->link_.loop();
    }
  }
  static void ask(int fd, uint16_t txn, uint8_t unit = 1) {
    uint8_t frame[16];
    const size_t n = write_mbap(frame, txn, unit, PDU, sizeof(PDU));
    ASSERT_EQ(::write(fd, frame, n), static_cast<ssize_t>(n));
  }
  // A request that the next pass finds in the socket.
  static void ask_and_settle(int fd, uint16_t txn) {
    ask(fd, txn);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  // The hub takes the request waiting in the link, if any.
  bool hub_takes() {
    uint8_t request[16];
    const size_t n = this->link_.available();
    return n == sizeof(PDU) + 3 && this->link_.read_array(request, n);
  }
  void hub_answers() {
    const uint8_t pdu[] = {0x03, 0x02, 0x12, 0x34};
    uint8_t reply[sizeof(pdu) + 3];
    this->link_.write_array(reply, write_rtu(reply, 0x01, pdu, sizeof(pdu)));
    this->passes(1);
  }
  // The transaction id of the reply the client received within 200 ms, or -1.
  static int reply_txn(int fd) {
    struct pollfd pfd{fd, POLLIN, 0};
    uint8_t buf[32];
    if (::poll(&pfd, 1, 200) != 1 || ::read(fd, buf, sizeof(buf)) < 7) {
      return -1;
    }
    return encode_uint16(buf[0], buf[1]);
  }

  SharedPort uart_;
  ModbusTcpUart link_{&uart_, true};
  int a_{-1};
  int b_{-1};
};

// The second request comes from A itself (true) or from B (false), after more than the turn timeout of quiet and
// before the reply to A's first request.
class ModbusTcpUartSecondRequest : public ModbusTcpUartSharedPort, public ::testing::WithParamInterface<bool> {};

TEST_P(ModbusTcpUartSecondRequest, AReplyLaterThanTheTurnTimeoutReachesItsClient) {
  const int second = GetParam() ? this->a_ : this->b_;
  ask(this->a_, 1);
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());
  this->at(1500);
  this->passes(1);
  ask_and_settle(second, 2);
  this->passes(3);
  // The second request waits for the reply to the first.
  EXPECT_EQ(this->link_.available(), 0u);

  this->hub_answers();
  EXPECT_EQ(reply_txn(this->a_), 1);
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());
  this->hub_answers();
  EXPECT_EQ(reply_txn(second), 2);
}

INSTANTIATE_TEST_SUITE_P(From, ModbusTcpUartSecondRequest, ::testing::Values(true, false),
                         [](const ::testing::TestParamInfo<bool> &info) { return info.param ? "A" : "B"; });

TEST_F(ModbusTcpUartSharedPort, AnUnansweredRequestReleasesTheTurnAfterTheReplyTimeout) {
  ask(this->a_, 1);
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());
  ask_and_settle(this->b_, 2);
  this->at(1500);
  this->passes(3);
  EXPECT_EQ(this->link_.available(), 0u);

  // The hub never answers A. After the reply timeout B gets the turn.
  this->at(2100);
  this->passes(5);
  ASSERT_TRUE(this->hub_takes());
  this->hub_answers();
  EXPECT_EQ(reply_txn(this->b_), 2);
  EXPECT_EQ(reply_txn(this->a_), -1);
}

TEST_F(ModbusTcpUartSharedPort, ARequestBehindABroadcastOutlastsASlowLoop) {
  // A broadcast and a request in one read. The request waits until the hub has read the broadcast.
  uint8_t frames[32];
  size_t n = write_mbap(frames, 1, 0, PDU, sizeof(PDU));
  n += write_mbap(frames + n, 2, 1, PDU, sizeof(PDU));
  ASSERT_EQ(::write(this->a_, frames, n), static_cast<ssize_t>(n));
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());

  // Past the turn timeout but inside the broadcast wait: the request is held back.
  this->at(1150);
  this->passes(3);
  EXPECT_EQ(this->link_.available(), 0u);

  // The next loop pass comes after more than the turn timeout and the broadcast turnaround delay.
  this->at(1250);
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());
  this->hub_answers();
  EXPECT_EQ(reply_txn(this->a_), 2);
}

TEST_F(ModbusTcpUartSharedPort, ARequestBehindABroadcastWaitsOnePassAfterALoopStall) {
  // A broadcast and a request in one read; the hub reads the broadcast, then the loop stalls past the wait.
  uint8_t frames[32];
  size_t n = write_mbap(frames, 1, 0, PDU, sizeof(PDU));
  n += write_mbap(frames + n, 2, 1, PDU, sizeof(PDU));
  ASSERT_EQ(::write(this->a_, frames, n), static_cast<ssize_t>(n));
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());

  // A bridge still holds the broadcast and sends it on this pass, so the request waits for the next one.
  this->at(1300);
  this->passes(1);
  EXPECT_EQ(this->link_.available(), 0u);
  this->passes(1);
  ASSERT_TRUE(this->hub_takes());
  this->hub_answers();
  EXPECT_EQ(reply_txn(this->a_), 2);
}

TEST_F(ModbusTcpUartSharedPort, ABridgeSendsABroadcastAndTheRequestBehindItApartAfterALoopStall) {
  SerialLine line;
  uint8_t block[uart::UARTBridgePipe::BLOCK_SIZE];
  uart::UARTBridgePipe pipe(&this->link_, &line, block);
  pipe.setup();
  // Code generation adds the bridge's 50 ms frame gap to the turnaround delay.
  this->link_.set_broadcast_wait(BROADCAST_TURNAROUND_MS + 50);
  const auto bridge_pass = [&pipe](uint32_t ms) { pipe.poll([ms] { return ms * 1000; }); };

  uint8_t frames[32];
  size_t n = write_mbap(frames, 1, 0, PDU, sizeof(PDU));
  n += write_mbap(frames + n, 2, 1, PDU, sizeof(PDU));
  ASSERT_EQ(::write(this->a_, frames, n), static_cast<ssize_t>(n));
  this->passes(3);
  bridge_pass(1000);
  ASSERT_TRUE(line.writes.empty());

  // The loop stalls past the wait while the bridge holds the broadcast. The link runs first in that pass.
  this->at(1300);
  this->passes(1);
  bridge_pass(1300);
  this->passes(1);
  bridge_pass(1310);
  this->at(1400);
  bridge_pass(1400);
  ASSERT_EQ(line.writes.size(), 2u);
  EXPECT_EQ(line.writes[0].size(), sizeof(PDU) + 3);
  EXPECT_EQ(line.writes[0][0], 0);
  EXPECT_EQ(line.writes[1].size(), sizeof(PDU) + 3);
  EXPECT_EQ(line.writes[1][0], 1);
  App.scheduler.cancel_timeout(&pipe);
}

TEST_F(ModbusTcpUartSharedPort, ABridgeThatReadsLaterInThePassStillSendsTheBroadcastAlone) {
  SerialLine line;
  uint8_t block[uart::UARTBridgePipe::BLOCK_SIZE];
  uart::UARTBridgePipe pipe(&this->link_, &line, block);
  pipe.setup();
  this->link_.set_broadcast_wait(BROADCAST_TURNAROUND_MS + 50);
  const auto bridge_pass = [&pipe](uint32_t ms) {
    ModbusTcpUartSharedPort::at(ms);
    pipe.poll([ms] { return ms * 1000; });
  };

  uint8_t frames[32];
  size_t n = write_mbap(frames, 1, 0, PDU, sizeof(PDU));
  n += write_mbap(frames + n, 2, 1, PDU, sizeof(PDU));
  ASSERT_EQ(::write(this->a_, frames, n), static_cast<ssize_t>(n));
  this->passes(3);
  // Each component has its own start time: the bridge reads the broadcast after the link's pass.
  bridge_pass(1005);
  // A component between them stalls past the wait, then the link runs with the bridge still holding the broadcast.
  this->at(1300);
  this->passes(1);
  bridge_pass(1310);
  this->passes(1);
  bridge_pass(1320);
  bridge_pass(1400);
  ASSERT_EQ(line.writes.size(), 2u);
  EXPECT_EQ(line.writes[0].size(), sizeof(PDU) + 3);
  EXPECT_EQ(line.writes[1].size(), sizeof(PDU) + 3);
  EXPECT_EQ(line.writes[1][0], 1);
  App.scheduler.cancel_timeout(&pipe);
}

TEST_F(ModbusTcpUartSharedPort, ABroadcastTheHubHasNotReadKeepsItsTurn) {
  ask(this->a_, 1, 0);
  this->passes(1);
  ASSERT_EQ(this->link_.available(), sizeof(PDU) + 3);
  ask_and_settle(this->b_, 2);
  // The hub reads nothing for a few passes. The broadcast stays, and B waits.
  this->passes(3);
  uint8_t taken[16];
  ASSERT_EQ(this->link_.available(), sizeof(PDU) + 3);
  ASSERT_TRUE(this->link_.read_array(taken, sizeof(PDU) + 3));
  EXPECT_EQ(taken[0], 0);

  this->at(1300);
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());
  this->hub_answers();
  EXPECT_EQ(reply_txn(this->b_), 2);
}

TEST_F(ModbusTcpUartSharedPort, AFirstRequestThatStopsHalfwayPassesTheTurnOn) {
  uint8_t frame[16];
  write_mbap(frame, 1, 1, PDU, sizeof(PDU));
  ASSERT_EQ(::write(this->a_, frame, 3), 3);
  this->passes(3);
  ask_and_settle(this->b_, 2);

  // A sends nothing more. After the turn timeout B gets the turn.
  this->at(1150);
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());
  this->hub_answers();
  EXPECT_EQ(reply_txn(this->b_), 2);
}

TEST_F(ModbusTcpUartSharedPort, ARequestCutOffByTheTurnTimeoutClosesItsConnection) {
  ask(this->a_, 1);
  this->passes(3);
  ASSERT_TRUE(this->hub_takes());

  // A's next request writes registers with the bytes of a whole Modbus TCP frame. Only its first part comes in time.
  uint8_t inner[16];
  const size_t inner_len = write_mbap(inner, 9, 1, PDU, sizeof(PDU));
  uint8_t pdu[32] = {0x10, 0x00, 0x00, 0x00, static_cast<uint8_t>(inner_len / 2), static_cast<uint8_t>(inner_len)};
  std::memcpy(pdu + 6, inner, inner_len);
  uint8_t request[48];
  const size_t head = write_mbap(request, 2, 1, pdu, 6 + inner_len) - inner_len;
  ASSERT_EQ(::write(this->a_, request, head), static_cast<ssize_t>(head));
  this->passes(3);
  this->hub_answers();
  EXPECT_EQ(reply_txn(this->a_), 1);
  this->at(1150);
  this->passes(3);

  // The rest comes after the turn timeout. It is no request of its own.
  [[maybe_unused]] const ssize_t sent = ::write(this->a_, request + head, inner_len);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  this->passes(3);
  EXPECT_EQ(this->link_.available(), 0u);
}

}  // namespace
}  // namespace esphome::modbus_tcp_uart::testing

#endif
