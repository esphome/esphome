#include "esphome/components/uart/bridge/uart_bridge.h"

#ifdef USE_HOST

#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace esphome::uart::testing {

// A UART with a wire: bytes wait until read, every write is recorded as one block with the time it was made.
class WireUart : public UARTComponent {
 public:
  explicit WireUart(uint32_t baud) { this->set_baud_rate(baud); }

  void write_array(const uint8_t *data, size_t len) override {
    this->writes.emplace_back(data, data + len);
    this->write_us.push_back(this->clock_us);
  }
  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty()) {
      return false;
    }
    *data = this->rx.front();
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->read_fails || this->rx.size() < len) {
      return false;
    }
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }
  size_t available() override { return this->rx.size(); }
  size_t available_for_write() override { return this->room; }
  UARTFlushResult flush() override { return UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  bool is_connected() override { return this->connected; }
  void set_rx_full_threshold(size_t threshold) override { this->rx_full_threshold_ = threshold; }
  void set_rx_timeout(size_t timeout) override { this->rx_timeout_ = timeout; }

  void receive(size_t len, uint8_t first = 0) {
    for (size_t i = 0; i < len; i++) {
      this->rx.push_back(static_cast<uint8_t>(first + i));
    }
  }
  std::vector<uint8_t> joined() const {
    std::vector<uint8_t> out;
    for (const auto &block : this->writes) {
      out.insert(out.end(), block.begin(), block.end());
    }
    return out;
  }

  std::vector<uint8_t> rx;
  std::vector<std::vector<uint8_t>> writes;
  std::vector<uint32_t> write_us;
  size_t room{SIZE_MAX};
  uint32_t clock_us{0};
  bool connected{true};
  bool read_fails{false};

 protected:
  void check_logger_conflict() override {}
};

// A virtual end that records each write as one block.
class VirtualEnd : public VirtualUARTComponent<1> {
 public:
  explicit VirtualEnd(uint32_t baud = 0) { this->set_baud_rate(baud); }

  void write_array(const uint8_t *data, size_t len) override { this->writes.emplace_back(data, data + len); }
  UARTFlushResult flush() override { return UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  bool is_connected() override { return this->connected; }

  std::vector<std::vector<uint8_t>> writes;
  bool connected{true};
};

// Reads how many requests for full-speed loop passes are open.
struct FastLoopRequests : public HighFrequencyLoopRequester {
  static uint8_t count() { return num_requests; }
};

// Takes the pipe's wake timer away when the test ends, so no later scheduler run calls a pipe that is gone.
struct WakeGuard {
  ~WakeGuard() { App.scheduler.cancel_timeout(this->pipe); }
  const UARTBridgePipe *pipe;
};

// A pass at now_us. It is read again after the send, so a destination whose write moves the clock on is seen.
static bool poll_at(UARTBridgePipe &pipe, const uint32_t &now_us) {
  return pipe.poll([&now_us] { return now_us; });
}

// Whether the pipe has a wake timer armed. It takes the timer away; the pipe arms it again once its deadline changes.
static bool take_wake(const UARTBridgePipe &pipe) { return App.scheduler.cancel_timeout(&pipe); }

// What the logger prints while action runs.
template<typename F> static std::string capture_logs(F action) {
  const auto previous_baud_rate = logger::global_logger->get_baud_rate();
  ::testing::internal::CaptureStdout();
  logger::global_logger->set_baud_rate(115200);
  action();
  logger::global_logger->set_baud_rate(previous_baud_rate);
  return ::testing::internal::GetCapturedStdout();
}

// The block buffers code generation gives the pipes; one pipe or bridge at a time uses them.
static uint8_t block_buffers[2][UARTBridgePipe::BLOCK_SIZE];

enum LinkEnds : uint8_t { FROM_WIRE = 1 << 0, TO_WIRE = 1 << 1 };
static constexpr auto WIRE_END = UARTBridgePipe::EndKind::END_KIND_WIRE;

// The source a, the destination b and the pipe from a to b, set up. A VirtualEnd pushes or takes whole blocks; a
// WireUart is read or timed as a line only when `ends` says so, and reports `to_room` as its room at setup. Call
// pipe.setup() again after changing a's driver settings.
template<typename From = WireUart, typename To = WireUart> struct Link {
  Link(uint32_t from_baud, uint32_t to_baud, uint8_t ends, size_t to_room = SIZE_MAX)
      : a(from_baud), b(to_baud), pipe(&a, &b, block_buffers[0]) {
    if constexpr (std::is_base_of_v<WireUart, To>) {
      this->b.room = to_room;
    }
    if constexpr (std::is_same_v<From, VirtualEnd>) {
      this->pipe.set_from_virtual(&this->a);
    } else if ((ends & FROM_WIRE) != 0) {
      this->pipe.set_from_kind(WIRE_END);
    }
    if constexpr (std::is_same_v<To, VirtualEnd>) {
      this->pipe.set_to_kind(UARTBridgePipe::EndKind::END_KIND_PUSHED);
    } else if ((ends & TO_WIRE) != 0) {
      this->pipe.set_to_kind(WIRE_END);
    }
    this->pipe.setup();
  }
  ~Link() { App.scheduler.cancel_timeout(&this->pipe); }

  From a;
  To b;
  UARTBridgePipe pipe;
};

static std::vector<uint8_t> frame(size_t len, uint8_t first = 0) {
  std::vector<uint8_t> out;
  out.reserve(len);
  for (size_t i = 0; i < len; i++) {
    out.push_back(static_cast<uint8_t>(first + i));
  }
  return out;
}

// 9600 baud 8N1: one character is 1042 us (rounded up), 3.5 characters 3646 us; 8 characters are on the wire for
// 8334 us.
static constexpr uint32_t GAP_9600_US = 3646;
static constexpr uint32_t WIRE_8_AT_9600_US = 8334;
static constexpr uint32_t MIN_GAP_US = 1750;
static constexpr uint32_t CHUNKED_GAP_US = 50000;

// A frame in one or two pieces leaves as one block once the source has been quiet for the frame gap after the last.
struct FrameGapCase {
  const char *name;
  uint32_t from_baud;
  uint8_t ends;
  uint32_t gap_us;
  size_t first;
  // A second piece `pause_us` after the first, inside the gap.
  size_t second;
  uint32_t pause_us;
};

TEST(UARTBridge, BlockLeavesOnlyAfterTheFrameGap) {
  static constexpr FrameGapCase CASES[] = {
      {"9600 baud", 9600, FROM_WIRE, GAP_9600_US, 8, 0, 0},
      {"pieces inside the gap", 9600, FROM_WIRE, GAP_9600_US, 5, 3, 3000},
      // At 115200 a pause of 500 us inside a frame is allowed (1.5 characters are 750 us there).
      {"at least 1750 us above 19200 baud", 115200, FROM_WIRE, MIN_GAP_US, 50, 159, 500},
      // tcp_uart: bytes come in chunks, so 20 ms between two parts of one frame is normal; its baud rate is not used.
      {"source that is not a line waits like the modbus hub", 9600, 0, CHUNKED_GAP_US, 10, 10, 20000},
      {"source without baud rate uses the chunk gap", 0, FROM_WIRE, CHUNKED_GAP_US, 10, 0, 0},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    Link<> link(c.from_baud, 9600, c.ends);
    auto &[a, b, pipe] = link;
    EXPECT_EQ(pipe.frame_gap_us(), c.gap_us);
    a.receive(c.first);
    EXPECT_TRUE(poll_at(pipe, 0));
    if (c.second != 0) {
      poll_at(pipe, c.pause_us);
      a.receive(c.second, static_cast<uint8_t>(c.first));
      poll_at(pipe, c.pause_us);
    }
    EXPECT_TRUE(poll_at(pipe, c.pause_us + c.gap_us - 1));
    EXPECT_TRUE(b.writes.empty());
    EXPECT_FALSE(poll_at(pipe, c.pause_us + c.gap_us));
    ASSERT_EQ(b.writes.size(), 1u);
    EXPECT_EQ(b.writes[0], frame(c.first + c.second));
  }
}

TEST(UARTBridge, IdlePassOnlyAsksForBytes) {
  const uint8_t before = FastLoopRequests::count();
  Link<> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  EXPECT_FALSE(pipe.poll(micros));
  a.receive(8);
  EXPECT_TRUE(pipe.poll(micros));
  EXPECT_EQ(a.available(), 0u);
  EXPECT_TRUE(b.writes.empty());
  // After the gap the block leaves and the fast loop is released.
  EXPECT_FALSE(poll_at(pipe, micros() + GAP_9600_US));
  EXPECT_EQ(b.joined(), frame(8));
  EXPECT_EQ(FastLoopRequests::count(), before);
}

TEST(UARTBridge, FullBlockLeavesWithoutWaiting) {
  Link<> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  b.room = 1024;
  a.receive(300);
  poll_at(pipe, 0);
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0].size(), UARTBridgePipe::BLOCK_SIZE);
  poll_at(pipe, 1);
  poll_at(pipe, 1 + GAP_9600_US);
  ASSERT_EQ(b.writes.size(), 2u);
  EXPECT_EQ(b.writes[1].size(), 300 - UARTBridgePipe::BLOCK_SIZE);
  EXPECT_EQ(b.joined(), frame(300));
}

TEST(UARTBridge, FullDriverBatchWaitsForTheRestOfTheFrame) {
  // ESP32 at 9600 with rx_full_threshold 8 and rx_timeout 2: the driver hands over 8 bytes once 8 are in. The last 8
  // bytes of a 16-byte reply show up after 8 characters plus the rx timeout (about 2.4 characters on the ESP32) and
  // some interrupt latency: 10937 us later.
  Link<WireUart, VirtualEnd> link(9600, 0, FROM_WIRE);
  auto &[a, b, pipe] = link;
  a.set_rx_full_threshold(8);
  a.set_rx_timeout(2);
  pipe.setup();
  a.receive(8);
  uint32_t t = 0;
  for (; t < 10937; t += 100) {
    poll_at(pipe, t);
  }
  EXPECT_TRUE(b.writes.empty());
  a.receive(8, 8);
  while (poll_at(pipe, t)) {
    t += 100;
  }
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0], frame(16));
}

TEST(UARTBridge, DestinationWithoutBaudRateGetsTheWholeBlock) {
  Link<> link(9600, 0, FROM_WIRE | TO_WIRE);
  auto &[a, b, pipe] = link;
  a.receive(20);
  poll_at(pipe, 0);
  poll_at(pipe, GAP_9600_US);
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0], frame(20));
  // Nothing to time on it, so the next block does not wait.
  a.receive(4, 20);
  poll_at(pipe, GAP_9600_US + 1);
  poll_at(pipe, 2 * GAP_9600_US + 1);
  EXPECT_EQ(b.writes.size(), 2u);
}

TEST(UARTBridge, UnknownRoomTakesTheWholeBlockInOneWrite) {
  Link<> link(115200, 115200, FROM_WIRE | TO_WIRE);
  auto &[a, b, pipe] = link;
  a.receive(200);
  poll_at(pipe, 0);
  EXPECT_FALSE(poll_at(pipe, MIN_GAP_US));
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0], frame(200));
}

TEST(UARTBridge, SmallRoomFeedsTheRestOnLaterPasses) {
  const uint8_t before = FastLoopRequests::count();
  Link<> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  b.room = 100;
  a.receive(200);
  poll_at(pipe, 0);
  poll_at(pipe, GAP_9600_US);
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0].size(), 100u);
  // The next frame stays in the source until this one is out.
  a.receive(4, 0xF0);
  b.room = 0;
  EXPECT_TRUE(poll_at(pipe, GAP_9600_US + 1));
  EXPECT_EQ(a.available(), 4u);
  b.room = 100;
  poll_at(pipe, GAP_9600_US + 2);
  EXPECT_EQ(b.joined(), frame(200));
  EXPECT_EQ(a.available(), 0u);
  // The next frame leaves after its own gap and the fast loop is released.
  EXPECT_FALSE(poll_at(pipe, GAP_9600_US + 2 + GAP_9600_US));
  EXPECT_EQ(b.writes.back(), frame(4, 0xF0));
  EXPECT_EQ(FastLoopRequests::count(), before);
}

TEST(UARTBridge, HardwareDestinationKeepsAFrameGapBetweenBlocks) {
  // 115200 in, 9600 out with a 128-byte FIFO: the second frame waits until the first has been on the 9600 wire for
  // 8 characters, plus 3.5 characters of silence.
  Link<> link(115200, 9600, FROM_WIRE | TO_WIRE, 128);
  auto &[a, b, pipe] = link;
  uint32_t t = 0;
  for (int f = 0; f < 2; f++) {
    a.receive(8, static_cast<uint8_t>(f * 8));
    for (int k = 0; k < 30; k++) {
      t += 100;
      b.clock_us = t;
      poll_at(pipe, t);
    }
  }
  while (poll_at(pipe, t)) {
    t += 100;
    b.clock_us = t;
  }
  ASSERT_EQ(b.writes.size(), 2u);
  EXPECT_GE(b.write_us[1] - b.write_us[0], WIRE_8_AT_9600_US + GAP_9600_US);
  EXPECT_EQ(b.joined(), frame(16));
}

TEST(UARTBridge, StreamCutIntoBlocksKeepsUpWithTheLine) {
  // 768 bytes at the line rate of 115200 baud: blocks cut at 256 bytes follow each other without a gap, so the
  // destination at the same rate never falls behind.
  const uint8_t before = FastLoopRequests::count();
  Link<> link(115200, 115200, FROM_WIRE | TO_WIRE, UARTBridgePipe::BLOCK_SIZE);
  auto &[a, b, pipe] = link;
  // 256 characters of 10 bits at 115200 baud.
  const uint32_t block_us = 22223;
  uint32_t t = 1000000;
  for (int k = 0; k < 3; k++) {
    a.receive(UARTBridgePipe::BLOCK_SIZE, static_cast<uint8_t>(k));
    b.clock_us = t;
    poll_at(pipe, t);
    ASSERT_EQ(b.writes.size(), static_cast<size_t>(k + 1));
    EXPECT_EQ(b.write_us[k], t);
    t += block_us;
  }
  // No fourth block comes: after a frame gap of quiet the stream has ended, and the fast loop is released.
  poll_at(pipe, t);
  EXPECT_EQ(FastLoopRequests::count(), before);
}

TEST(UARTBridge, WaitForTheLineArmsATimerInsteadOfTheFastLoop) {
  const uint8_t before = FastLoopRequests::count();
  Link<VirtualEnd, WireUart> link(0, 9600, TO_WIRE);
  auto &[a, b, pipe] = link;
  // No room while the blocks are pushed, so the first goes out on a pass at a time the test sets.
  b.room = 0;
  const auto first = frame(200);
  const auto second = frame(8, 0x80);
  a.inject_rx(first.data(), first.size());
  a.inject_rx(second.data(), second.size());
  b.room = SIZE_MAX;
  const uint32_t start = 1000000;
  EXPECT_TRUE(poll_at(pipe, start));
  ASSERT_EQ(b.writes.size(), 1u);
  // 200 characters are on the wire for 208334 us: the second block waits on a timer, the loop never runs fast.
  const uint32_t hold = 208334 + GAP_9600_US;
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_TRUE(take_wake(pipe));
  // The deadline has not changed, so later passes leave the timer as it is.
  EXPECT_TRUE(poll_at(pipe, start + 1000));
  EXPECT_TRUE(poll_at(pipe, start + hold - 1));
  EXPECT_FALSE(take_wake(pipe));
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_EQ(b.writes.size(), 1u);
  EXPECT_FALSE(poll_at(pipe, start + hold));
  ASSERT_EQ(b.writes.size(), 2u);
  EXPECT_FALSE(take_wake(pipe));
  EXPECT_EQ(FastLoopRequests::count(), before);
}

TEST(UARTBridge, TimerWithItsDeadlineOnZeroIsCancelledToo) {
  // 0 is the value for no timer; a deadline that lands on it still counts as one.
  Link<VirtualEnd, WireUart> link(0, 9600, TO_WIRE, 0);
  auto &[a, b, pipe] = link;
  const auto first = frame(200);
  const auto second = frame(8, 0x80);
  a.inject_rx(first.data(), first.size());
  a.inject_rx(second.data(), second.size());
  b.room = SIZE_MAX;
  const uint32_t hold = 208334 + GAP_9600_US;
  const uint32_t start = 0u - hold;
  EXPECT_TRUE(poll_at(pipe, start));
  EXPECT_FALSE(poll_at(pipe, start + hold));
  ASSERT_EQ(b.writes.size(), 2u);
  EXPECT_FALSE(take_wake(pipe));
}

TEST(UARTBridge, FastLoopRunsOnlyWhileAFrameComesIn) {
  const uint8_t before = FastLoopRequests::count();
  Link<> link(9600, 9600, FROM_WIRE | TO_WIRE, 128);
  auto &[a, b, pipe] = link;
  EXPECT_FALSE(poll_at(pipe, 0));
  EXPECT_EQ(FastLoopRequests::count(), before);
  a.receive(8);
  EXPECT_TRUE(poll_at(pipe, 0));
  EXPECT_EQ(FastLoopRequests::count(), before + 1);
  EXPECT_FALSE(take_wake(pipe));
  EXPECT_TRUE(poll_at(pipe, GAP_9600_US - 1));
  EXPECT_EQ(FastLoopRequests::count(), before + 1);
  // The frame is out in one write and nothing waits: no fast loop, no timer.
  EXPECT_FALSE(poll_at(pipe, GAP_9600_US));
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_FALSE(take_wake(pipe));
  EXPECT_FALSE(poll_at(pipe, GAP_9600_US + 1));
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_FALSE(take_wake(pipe));
}

// A send that waits arms a timer for the wait rounded up to whole milliseconds.
struct WakeDelayCase {
  const char *name;
  uint32_t baud;
  size_t room;
  size_t first;
  // The second frame arrives `second_at_us` after the first frame left.
  uint32_t second_at_us;
  uint32_t wake_ms;
};

TEST(UARTBridge, TimerDelayIsTheWaitRoundedUp) {
  static constexpr WakeDelayCase CASES[] = {
      // The next frame waits 8 characters plus 3.5 on the 9600 wire from when the first left, 11980 us: at 3646 us
      // it has 8334 us left.
      {"frame gap on the line", 9600, 128, 8, 0, 9},
      {"frame gap on the line, a whole millisecond", 9600, 128, 8, 334, 8},
      // 100 of 200 bytes fit; the rest waits for room for 32 characters of 87 us, 2784 us.
      {"room for 32 characters", 115200, 100, 200, 0, 3},
      // 100 of 110 bytes fit; the rest waits for room for its 10 characters, 870 us.
      {"room for the rest of the block", 115200, 100, 110, 0, 1},
      // A 16-byte FIFO takes 16 of 64 bytes; the rest waits for 8 of them to go out, 696 us, before they all drain.
      {"room for half of what the last write queued", 115200, 16, 64, 0, 1},
  };
  const uint8_t before = FastLoopRequests::count();
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    // The scheduler counts whole milliseconds: try again when one began while the timer was armed.
    for (int attempt = 0;; attempt++) {
      Link<> link(c.baud, c.baud, FROM_WIRE | TO_WIRE, c.room);
      auto &[a, b, pipe] = link;
      const uint32_t gap_us = pipe.frame_gap_us();
      a.receive(c.first);
      poll_at(pipe, 0);
      uint32_t t = gap_us;
      if (c.first < c.room) {
        poll_at(pipe, t);
        ASSERT_EQ(b.writes.size(), 1u);
        a.receive(4, 0x80);
        t += c.second_at_us;
        poll_at(pipe, t);
        t += gap_us;
      }
      const uint32_t armed_ms = millis();
      poll_at(pipe, t);
      App.scheduler.process_to_add();
      const auto next = App.scheduler.next_schedule_in(armed_ms);
      const bool same_ms = millis() == armed_ms;
      ASSERT_TRUE(take_wake(pipe));
      if (!same_ms && attempt < 10) {
        continue;
      }
      EXPECT_EQ(FastLoopRequests::count(), before);
      ASSERT_TRUE(next.has_value());
      EXPECT_EQ(next.value_or(0), c.wake_ms);
      break;
    }
  }
}

TEST(UARTBridge, TimerSendsTheBlockThatWaitedForTheLine) {
  // Two pushed frames for a 115200 line: the second goes out from the timer, 13 characters plus 3.5 after the first.
  const uint8_t before = FastLoopRequests::count();
  Link<VirtualEnd, WireUart> link(0, 115200, TO_WIRE, 128);
  auto &[a, b, pipe] = link;
  const auto first = frame(13);
  const auto second = frame(8, 0x40);
  a.inject_rx(first.data(), first.size());
  a.inject_rx(second.data(), second.size());
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(FastLoopRequests::count(), before);
  for (int i = 0; i < 200 && b.writes.size() < 2; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    App.scheduler.call(millis());
  }
  ASSERT_EQ(b.writes.size(), 2u);
  EXPECT_EQ(b.writes[1], second);
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_FALSE(take_wake(pipe));
}

TEST(UARTBridge, VirtualSourcePushesTheWholeBlockAtOnce) {
  Link<VirtualEnd, WireUart> link(0, 9600, TO_WIRE, 128);
  auto &[a, b, pipe] = link;
  const auto request = frame(8);
  a.inject_rx(request.data(), request.size());
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0], request);
  EXPECT_EQ(pipe.frame_gap_us(), 0u);
}

TEST(UARTBridge, SecondPushIsItsOwnBlockAfterTheGap) {
  // A broadcast and the next request pushed in one call keep 3.5 characters of silence between them.
  Link<VirtualEnd, WireUart> link(0, 9600, TO_WIRE);
  auto &[a, b, pipe] = link;
  // No room while they are pushed, so the first goes out on a pass at a time the test sets.
  b.room = 0;
  const auto broadcast = frame(13);
  const auto request = frame(8, 0x40);
  a.inject_rx(broadcast.data(), broadcast.size());
  a.inject_rx(request.data(), request.size());
  b.room = 128;
  const uint32_t start = 1000000;
  EXPECT_TRUE(poll_at(pipe, start));
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0], broadcast);
  // 13 characters are on the wire for 13542 us.
  const uint32_t hold = 13542 + GAP_9600_US;
  EXPECT_TRUE(poll_at(pipe, start + hold - 1));
  EXPECT_EQ(b.writes.size(), 1u);
  EXPECT_FALSE(poll_at(pipe, start + hold));
  ASSERT_EQ(b.writes.size(), 2u);
  EXPECT_EQ(b.writes[1], request);
}

TEST(UARTBridge, PushThatDoesNotFitIsDroppedWhole) {
  Link<VirtualEnd, WireUart> link(0, 9600, 0);
  auto &[a, b, pipe] = link;
  b.room = 10;
  const auto first = frame(200);
  const auto second = frame(100, 0x80);
  const auto third = frame(50, 0xC0);
  a.inject_rx(first.data(), first.size());
  a.inject_rx(second.data(), second.size());
  a.inject_rx(third.data(), third.size());
  // A fourth one while the third waits behind the first.
  a.inject_rx(second.data(), 1);
  b.room = SIZE_MAX;
  for (uint32_t t = 0; poll_at(pipe, t); t++) {
  }
  std::vector<uint8_t> want(first);
  want.insert(want.end(), third.begin(), third.end());
  EXPECT_EQ(b.joined(), want);
}

TEST(UARTBridge, PushThatFinishesThePendingBlockStopsTheTimer) {
  const uint8_t before = FastLoopRequests::count();
  Link<VirtualEnd, WireUart> link(0, 9600, 0);
  auto &[a, b, pipe] = link;
  b.room = 4;
  const auto first = frame(10);
  a.inject_rx(first.data(), first.size());
  // The rest waits for room on a timer.
  EXPECT_EQ(FastLoopRequests::count(), before);
  App.scheduler.process_to_add();
  EXPECT_TRUE(App.scheduler.next_schedule_in(millis()).has_value());
  b.room = 1000;
  const auto second = frame(5, 10);
  a.inject_rx(second.data(), second.size());
  for (int i = 0; i < 5; i++) {
    pipe.poll(micros);
  }
  EXPECT_EQ(b.joined(), frame(15));
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_FALSE(take_wake(pipe));
}

TEST(UARTBridge, DestinationNotConnectedDropsAndReleasesTheLoop) {
  // tcp_uart in server role while no client is connected.
  const uint8_t before = FastLoopRequests::count();
  Link<> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  b.connected = false;
  b.room = 0;
  a.receive(8);
  for (uint32_t t = 0; t < 100000; t += 1000) {
    poll_at(pipe, t);
  }
  EXPECT_EQ(a.available(), 0u);
  EXPECT_TRUE(b.writes.empty());
  EXPECT_EQ(FastLoopRequests::count(), before);
  // The next client gets only what arrives after it connected.
  b.connected = true;
  b.room = SIZE_MAX;
  a.receive(4, 0x40);
  poll_at(pipe, 100000);
  poll_at(pipe, 100000 + GAP_9600_US);
  EXPECT_EQ(b.joined(), frame(4, 0x40));
}

TEST(UARTBridge, DropAfterAPartialWriteCountsOnlyTheUnsentBytes) {
  for (bool connected : {false, true}) {
    SCOPED_TRACE(connected);
    Link<> link(9600, 9600, FROM_WIRE);
    auto &[a, b, pipe] = link;
    b.room = 100;
    a.receive(200);
    poll_at(pipe, 0);
    poll_at(pipe, GAP_9600_US);
    ASSERT_EQ(b.joined().size(), 100u);
    // The rest is dropped: at once for a destination that went away, after a second for one that stays full.
    b.connected = connected;
    b.room = 0;
    const std::string logs = capture_logs([&] {
      for (uint32_t t = GAP_9600_US + 1000; t < GAP_9600_US + 2000000; t += 1000) {
        poll_at(pipe, t);
      }
    });
    const char *why = connected ? "Destination stalled" : "Destination not connected";
    EXPECT_NE(logs.find(std::string(why) + ", dropped 100 bytes"), std::string::npos) << logs;
  }
}

TEST(UARTBridge, PushForADestinationThatIsNotConnectedIsDropped) {
  const uint8_t before = FastLoopRequests::count();
  Link<VirtualEnd, WireUart> link(0, 9600, 0);
  auto &[a, b, pipe] = link;
  b.connected = false;
  b.room = 0;
  const auto request = frame(8);
  a.inject_rx(request.data(), request.size());
  EXPECT_FALSE(poll_at(pipe, 0));
  EXPECT_EQ(FastLoopRequests::count(), before);
  b.connected = true;
  b.room = SIZE_MAX;
  EXPECT_FALSE(poll_at(pipe, 1));
  EXPECT_TRUE(b.writes.empty());
}

// Runs action with App.get_loop_component_start_time() at now_ms, which rate-limits the drop warnings.
template<typename F> static void at_loop_ms(uint32_t now_ms, F action) {
  const uint32_t previous_ms = App.get_loop_component_start_time();
  {
    const LoopBlockingGuard pass{nullptr, nullptr, now_ms};
  }
  action();
  {
    const LoopBlockingGuard pass{nullptr, nullptr, previous_ms};
  }
}

TEST(UARTBridge, HeldBackDropsAreCountedInTheNextWarning) {
  Link<> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  b.connected = false;
  const auto drop = [&](size_t len) {
    a.receive(len);
    return capture_logs([&] { poll_at(pipe, 0); });
  };
  const uint32_t start_ms = App.get_loop_component_start_time();
  at_loop_ms(start_ms, [&] {
    const std::string logs = drop(12);
    EXPECT_NE(logs.find("Destination not connected, dropped 12 bytes"), std::string::npos) << logs;
    EXPECT_EQ(logs.find("more since"), std::string::npos) << logs;
    EXPECT_EQ(drop(3000).find("dropped"), std::string::npos);
    EXPECT_EQ(drop(400).find("dropped"), std::string::npos);
  });
  at_loop_ms(start_ms + UARTBridgePipe::DROP_LOG_INTERVAL_MS, [&] {
    const std::string logs = drop(5);
    EXPECT_NE(logs.find("Destination not connected, dropped 5 bytes (3400 more since the last warning)"),
              std::string::npos)
        << logs;
  });
  // The count starts again after each warning.
  at_loop_ms(start_ms + 2 * UARTBridgePipe::DROP_LOG_INTERVAL_MS, [&] {
    const std::string logs = drop(7);
    EXPECT_NE(logs.find("dropped 7 bytes"), std::string::npos) << logs;
    EXPECT_EQ(logs.find("more since"), std::string::npos) << logs;
  });
}

TEST(UARTBridge, FailedSourceReadIsReportedWithoutCountingBytesAsDropped) {
  // Both reads: the one that collects a block, and the one that drains the source for a destination not connected.
  for (bool connected : {true, false}) {
    SCOPED_TRACE(connected);
    Link<> link(9600, 9600, FROM_WIRE);
    auto &[a, b, pipe] = link;
    b.connected = connected;
    a.receive(8);
    a.read_fails = true;
    const std::string logs = capture_logs([&] { poll_at(pipe, 0); });
    EXPECT_NE(logs.find("Source read failed"), std::string::npos) << logs;
    // The bytes are still in the driver, so they are not reported as lost.
    EXPECT_EQ(logs.find("dropped"), std::string::npos) << logs;
    EXPECT_TRUE(b.writes.empty());
    EXPECT_EQ(a.rx.size(), 8u);
  }
}

TEST(UARTBridge, SourceReadRecoversAfterFailure) {
  Link<> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  a.receive(8);
  a.read_fails = true;
  poll_at(pipe, 0);
  a.read_fails = false;
  poll_at(pipe, 1);
  poll_at(pipe, 1 + GAP_9600_US);
  EXPECT_EQ(b.joined(), frame(8));
}

TEST(UARTBridge, SourceIsDrainedAfterFailureWhileDestinationNotConnected) {
  Link<> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  b.connected = false;
  a.receive(8);
  a.read_fails = true;
  poll_at(pipe, 0);
  EXPECT_EQ(a.rx.size(), 8u);
  a.read_fails = false;
  poll_at(pipe, 1);
  EXPECT_EQ(a.rx.size(), 0u);
  EXPECT_TRUE(b.writes.empty());
}

TEST(UARTBridge, ConstantOver256BytesIsLoggedWithItsReason) {
  // On ESP8266 a constant payload is copied to the stack for the sink, 256 bytes at most.
  Link<VirtualEnd, WireUart> link(0, 9600, TO_WIRE);
  auto &[a, b, pipe] = link;
  const auto payload = frame(257);
  const std::string logs = capture_logs([&] { EXPECT_TRUE(a.inject_rx_progmem(payload.data(), payload.size())); });
  EXPECT_NE(logs.find("Constant longer than a block, dropped 257 bytes"), std::string::npos) << logs;
  EXPECT_TRUE(b.writes.empty());
}

TEST(UARTBridge, DestinationThatTakesNothingIsDroppedAfterASecond) {
  // A connected destination that never has room, e.g. an output that only reads, or a UART whose driver failed.
  const uint8_t before = FastLoopRequests::count();
  Link<> link(9600, 9600, FROM_WIRE | TO_WIRE, 0);
  auto &[a, b, pipe] = link;
  a.receive(8);
  poll_at(pipe, 0);
  // A FIFO that is full for a moment is retried on a timer; after 20 ms without room only the normal passes do.
  EXPECT_TRUE(poll_at(pipe, CHUNKED_GAP_US));
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_TRUE(take_wake(pipe));
  EXPECT_TRUE(poll_at(pipe, CHUNKED_GAP_US + 20000));
  EXPECT_EQ(FastLoopRequests::count(), before);
  EXPECT_FALSE(take_wake(pipe));
  a.receive(4, 0x40);
  EXPECT_TRUE(poll_at(pipe, CHUNKED_GAP_US + 999999));
  EXPECT_EQ(a.available(), 4u);
  EXPECT_FALSE(poll_at(pipe, CHUNKED_GAP_US + 1000000));
  // The source is read again; the dropped block never goes out.
  b.room = SIZE_MAX;
  poll_at(pipe, 2000000);
  poll_at(pipe, 2000000 + CHUNKED_GAP_US);
  EXPECT_EQ(b.joined(), frame(4, 0x40));
}

// A destination whose write blocks, as one that cannot report its room does; the next frame starts arriving
// meanwhile.
class BlockingWire : public WireUart {
 public:
  using WireUart::WireUart;

  void write_array(const uint8_t *data, size_t len) override {
    WireUart::write_array(data, len);
    if (this->source != nullptr && data[len - 1] == this->last_byte) {
      this->source->receive(3, 0x80);
      this->source = nullptr;
    }
  }

  WireUart *source{nullptr};
  uint8_t last_byte{0};
};

TEST(UARTBridge, BytesThatArriveDuringABlockingWriteAreTimedFromItsEnd) {
  Link<WireUart, BlockingWire> link(9600, 9600, FROM_WIRE);
  auto &[a, b, pipe] = link;
  a.receive(8);
  b.source = &a;
  b.last_byte = 7;
  poll_at(pipe, 0);
  poll_at(pipe, GAP_9600_US);
  ASSERT_EQ(b.source, nullptr);
  // The write took 6 ms. The three bytes that arrived meanwhile are seen on the next pass and timed from there.
  const uint32_t end = GAP_9600_US + 6000;
  poll_at(pipe, end);
  poll_at(pipe, end + GAP_9600_US - 1);
  ASSERT_EQ(b.joined(), frame(8));
  a.receive(5, 0x83);
  poll_at(pipe, end + GAP_9600_US - 1);
  poll_at(pipe, end + 2 * GAP_9600_US - 1);
  EXPECT_EQ(b.writes.back(), frame(8, 0x80));
}

TEST(UARTBridge, PolledSourceGivesAVirtualDestinationTheWholeBlock) {
  Link<WireUart, VirtualEnd> link(9600, 0, FROM_WIRE);
  auto &[a, b, pipe] = link;
  a.receive(209);
  poll_at(pipe, 0);
  poll_at(pipe, GAP_9600_US);
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0], frame(209));
}

// 115200 baud 8N1: a byte is on the wire for 86.8 us, here 87 us. Modbus RTU allows the next frame after 3.5 quiet
// characters, which is 1750 us above 19200 baud. The loop passes every 100 us while the bridge has bytes. The
// destinations below take each block in one write, so their writes show where the bridge ended each frame.
static constexpr uint32_t CHAR_115200_US = 87;
static constexpr uint32_t T35_115200_US = 1750;
static constexpr uint32_t PASS_US = 100;

// When each byte of `frames` is in at the receiving UART: one per character of `char_us`, each frame `gap_us` after
// the last.
static std::vector<uint32_t> line_times(const std::vector<std::vector<uint8_t>> &frames, uint32_t start_us,
                                        uint32_t gap_us, uint32_t char_us = CHAR_115200_US) {
  std::vector<uint32_t> at;
  uint32_t t = start_us;
  for (const auto &f : frames) {
    for (size_t i = 0; i < f.size(); i++) {
      t += char_us;
      at.push_back(t);
    }
    t += gap_us;
  }
  return at;
}

// As the ESP32 driver hands the bytes over: `threshold` at a time once that many are in, or 2 quiet characters after
// the last one.
static std::vector<uint32_t> in_bursts(const std::vector<uint32_t> &at, size_t threshold) {
  std::vector<uint32_t> shown(at.size());
  size_t first = 0;
  for (size_t i = 0; i < at.size(); i++) {
    const bool full = i + 1 - first >= threshold;
    const bool quiet = i + 1 == at.size() || at[i + 1] - at[i] > 2 * CHAR_115200_US;
    if (full || quiet) {
      for (size_t k = first; k <= i; k++) {
        shown[k] = full ? at[i] : at[i] + 2 * CHAR_115200_US;
      }
      first = i + 1;
    }
  }
  return shown;
}

// Hands the bytes of `frames` to `a` at the times in `shown` and polls the pipe on every loop pass until all is out.
// `pass_us` is the time between two passes, or a function that gives it before each.
template<typename PassUs = uint32_t>
static void play(UARTBridgePipe &pipe, WireUart &a, WireUart &b, const std::vector<std::vector<uint8_t>> &frames,
                 const std::vector<uint32_t> &shown, PassUs pass_us = PASS_US) {
  std::vector<uint8_t> bytes;
  for (const auto &f : frames) {
    bytes.insert(bytes.end(), f.begin(), f.end());
  }
  size_t next = 0;
  const auto next_pass_us = [&pass_us]() -> uint32_t {
    if constexpr (std::is_invocable_v<PassUs>) {
      return pass_us();
    } else {
      return pass_us;
    }
  };
  // 100 ms after the last byte everything is out.
  for (uint32_t now = 0; now < shown.back() + 100000; now += next_pass_us()) {
    for (; next < bytes.size() && shown[next] <= now; next++) {
      a.rx.push_back(bytes[next]);
    }
    b.clock_us = now;
    poll_at(pipe, now);
  }
}

static std::vector<size_t> sizes(const std::vector<std::vector<uint8_t>> &blocks) {
  std::vector<size_t> out;
  for (const auto &block : blocks) {
    out.push_back(block.size());
  }
  return out;
}

TEST(UARTBridge, LoneFrameArrivingByteByByteLeavesWhole) {
  // A driver that hands over each byte as it comes in (ESP8266 hardware serial, RP2040): a 64-byte frame is read over
  // many passes and leaves as one block.
  const auto reply = frame(64);
  Link<> link(115200, 115200, FROM_WIRE | TO_WIRE, UARTBridgePipe::BLOCK_SIZE);
  auto &[a, b, pipe] = link;
  play(pipe, a, b, {reply}, line_times({reply}, 1000, T35_115200_US));
  EXPECT_EQ(sizes(b.writes), std::vector<size_t>{64});
  EXPECT_EQ(b.joined(), reply);
}

// Two frames 3.5 characters apart, from a driver that hands over each byte as it comes in. Whatever the offset between
// the line and the loop passes, the destination gets two blocks.
struct ModbusGapCase {
  const char *name;
  size_t first;
  size_t second;
  std::vector<uint32_t> passes_us;
  // Least time between the two writes on the destination, or 0.
  uint32_t min_write_gap_us;
};

TEST(UARTBridge, FramesAtTheModbusGapStayApartWhenBytesComeOneByOne) {
  const ModbusGapCase cases[] = {
      // Also with a busier loop that passes every 300 us.
      {"two 8-byte requests", 8, 8, {PASS_US, 3 * PASS_US}, 0},
      // 255 bytes are 125 registers. If the first byte of the second reply went out with the first, the rest of it
      // would wait for its own gap: a pause of more than 1.5 characters inside the second reply on the destination.
      {"two long replies", 255, 255, {PASS_US}, 0},
      // A 256-byte frame fills one block, so its length cannot tell whether more follows. The next frame waits until
      // the first one is out, 256 characters of 87 us (22223 us), and the line was quiet for 3.5 characters.
      {"frame that fills a block, then a request", 256, 8, {PASS_US, 3 * PASS_US}, 22223 + T35_115200_US},
  };
  for (const auto &c : cases) {
    const auto first = frame(c.first);
    const auto second = frame(c.second, 0x80);
    std::vector<uint8_t> both(first);
    both.insert(both.end(), second.begin(), second.end());
    for (uint32_t pass_us : c.passes_us) {
      for (uint32_t offset = 0; offset < pass_us; offset += pass_us / 10) {
        SCOPED_TRACE(::testing::Message() << c.name << ", pass " << pass_us << " us, offset " << offset << " us");
        Link<> link(115200, 115200, FROM_WIRE | TO_WIRE, UARTBridgePipe::BLOCK_SIZE);
        auto &[a, b, pipe] = link;
        play(pipe, a, b, {first, second}, line_times({first, second}, 1000 + offset, T35_115200_US), pass_us);
        ASSERT_EQ(sizes(b.writes), (std::vector<size_t>{c.first, c.second}));
        EXPECT_EQ(b.joined(), both);
        if (c.min_write_gap_us != 0) {
          EXPECT_GE(b.write_us[1] - b.write_us[0], c.min_write_gap_us);
        }
      }
    }
  }
}

TEST(UARTBridge, FramesAtTheModbusGapStayApartAtTwelveHundredBaud) {
  // At 1200 baud a character takes 8334 us and the gap is 29167 us, longer than the 16 ms loop. Bytes come one by
  // one; the loop passes every 100 us while the pipe asks for it, else every 16 ms. A last byte seen up to 16 ms late
  // would leave the next frame, sent after 3.5 quiet characters, inside the gap and joined to the first.
  static constexpr uint32_t CHAR_1200_US = 8334;
  static constexpr uint32_t SLOW_PASS_US = 16000;
  const auto first = frame(8);
  const auto second = frame(8, 0x80);
  for (uint32_t offset = 0; offset < SLOW_PASS_US; offset += 1000) {
    SCOPED_TRACE(offset);
    const uint8_t before = FastLoopRequests::count();
    Link<> link(1200, 1200, FROM_WIRE | TO_WIRE, UARTBridgePipe::BLOCK_SIZE);
    auto &[a, b, pipe] = link;
    play(pipe, a, b, {first, second}, line_times({first, second}, offset, 29167, CHAR_1200_US),
         [before] { return FastLoopRequests::count() > before ? PASS_US : SLOW_PASS_US; });
    EXPECT_EQ(sizes(b.writes), (std::vector<size_t>{8, 8}));
    std::vector<uint8_t> both(first);
    both.insert(both.end(), second.begin(), second.end());
    EXPECT_EQ(b.joined(), both);
  }
}

TEST(UARTBridge, FramesAtTheModbusGapStayApartWhenTheDriverHandsOverBursts) {
  // The ESP32 driver at 115200 hands over 114 bytes once that many are in (10 ms) or the rest 2 quiet characters
  // after the last byte, so the next frame shows up only when it is complete or 114 bytes long.
  for (size_t len : {8u, 255u}) {
    const auto first = frame(len);
    const auto second = frame(len, 0x80);
    for (uint32_t offset = 0; offset < PASS_US; offset += 10) {
      SCOPED_TRACE(offset);
      Link<> link(115200, 115200, FROM_WIRE | TO_WIRE, UARTBridgePipe::BLOCK_SIZE);
      auto &[a, b, pipe] = link;
      a.set_rx_full_threshold(114);
      a.set_rx_timeout(2);
      pipe.setup();
      play(pipe, a, b, {first, second}, in_bursts(line_times({first, second}, 1000 + offset, T35_115200_US), 114));
      EXPECT_EQ(sizes(b.writes), (std::vector<size_t>{len, len}));
    }
  }
}

TEST(UARTBridge, StreamOfDriverBatchesFillsEveryBlock) {
  // A stream of 114-byte batches: the third is read as 28 bytes that fill the block and 86 on the next pass. The 86
  // are still part of a batch, so they wait for the next one instead of ending a frame, which would put a frame gap on
  // the destination.
  const auto stream = frame(9 * 114);
  for (uint32_t offset = 0; offset < PASS_US; offset += 10) {
    SCOPED_TRACE(offset);
    Link<> link(115200, 115200, FROM_WIRE | TO_WIRE, UARTBridgePipe::BLOCK_SIZE);
    auto &[a, b, pipe] = link;
    a.set_rx_full_threshold(114);
    a.set_rx_timeout(2);
    pipe.setup();
    play(pipe, a, b, {stream}, in_bursts(line_times({stream}, 1000 + offset, T35_115200_US), 114));
    EXPECT_EQ(sizes(b.writes), (std::vector<size_t>{256, 256, 256, 256, 2}));
    EXPECT_EQ(b.joined(), stream);
  }
}

// A line whose UART cannot report its room, as on the RP2040: a write returns once its last byte is in the 32-byte TX
// FIFO, so while the FIFO is full it blocks and moves the clock on. With tx_fifo 0, as ESP8266 software serial, a write
// returns once its last byte is on the line. Received bytes wait in 256 bytes of buffer and the 32-byte RX FIFO; more
// are lost. Both ends of a bridge share one clock.
class Rp2040Line : public WireUart {
 public:
  static constexpr size_t RX_ROOM = 256 + 32;

  Rp2040Line(uint32_t baud, uint32_t &clock_us)
      : WireUart(baud), char_us((10 * 1000000 + baud - 1) / baud), clock_us_(clock_us) {}

  void write_array(const uint8_t *data, size_t len) override {
    WireUart::write_array(data, len);
    for (size_t i = 0; i < len; i++) {
      this->on_line_us.push_back(std::max(this->line_free_us_, this->clock_us_));
      this->line_free_us_ = this->on_line_us.back() + this->char_us;
    }
    const uint32_t fifo_us = this->tx_fifo * this->char_us;
    if (this->line_free_us_ > this->clock_us_ + fifo_us) {
      this->clock_us_ = this->line_free_us_ - fifo_us;
    }
  }
  // A byte from the other device has come in.
  void hear(uint8_t byte) {
    if (this->rx.size() < RX_ROOM) {
      this->rx.push_back(byte);
    } else {
      this->lost++;
    }
  }
  // The longest silence between two written bytes on the line.
  uint32_t longest_pause_us() const {
    uint32_t longest = 0;
    for (size_t i = 1; i < this->on_line_us.size(); i++) {
      longest = std::max(longest, this->on_line_us[i] - this->on_line_us[i - 1] - this->char_us);
    }
    return longest;
  }

  const uint32_t char_us;
  uint32_t tx_fifo{32};
  std::vector<uint32_t> on_line_us;  // when each written byte starts on the line
  size_t lost{0};

 protected:
  uint32_t &clock_us_;
  uint32_t line_free_us_{0};
};

// One loop pass: both directions are polled as UARTBridge::loop() does, then other components take pass_us.
static void loop_pass(UARTBridgePipe &ab, UARTBridgePipe *ba, uint32_t &clock_us, uint32_t pass_us = PASS_US) {
  poll_at(ab, clock_us);
  if (ba != nullptr) {
    poll_at(*ba, clock_us);
  }
  clock_us += pass_us;
}

TEST(UARTBridge, LineThatCannotReportItsRoomStillRunsFull) {
  // 115200 baud with the room unknown, as on the RP2040. Each write takes what the line sent since the last one
  // returned, so no write blocks for a whole block. 4096 bytes waiting in the source keep the line busy, also when a
  // loop pass takes 1 or 2 ms (the TX FIFO lasts 32 characters, 2.8 ms): they are out in 4096 characters of 87 us,
  // within 3 %, without a pause between two bytes.
  for (uint32_t pass_us : {PASS_US, 1000u, 2000u}) {
    SCOPED_TRACE(pass_us);
    uint32_t clock_us = 1000000;
    Rp2040Line a(115200, clock_us);
    Rp2040Line b(115200, clock_us);
    UARTBridgePipe pipe(&a, &b, block_buffers[0]);
    const WakeGuard guard{&pipe};
    pipe.set_from_kind(WIRE_END);
    pipe.set_to_kind(WIRE_END);
    pipe.setup();
    a.receive(4096);
    while (b.on_line_us.size() < 4096 && clock_us < 2000000) {
      loop_pass(pipe, nullptr, clock_us, pass_us);
    }
    ASSERT_EQ(b.joined(), frame(4096));
    // More writes than the 16 blocks: none of them waited for a whole block.
    EXPECT_GT(b.writes.size(), 16u);
    EXPECT_LE(b.on_line_us.back() + b.char_us - b.on_line_us.front(), 4096 * b.char_us * 103 / 100);
    EXPECT_EQ(b.longest_pause_us(), 0u);
  }
}

TEST(UARTBridge, FrameLeavesInOneWriteToALineWithoutTxFifo) {
  // A line that cannot report its room and has no TX FIFO, as ESP8266 software serial: a pause between two writes is a
  // pause on the line. A 64-byte frame at 19200 baud with loop passes of 1 ms leaves in one write, without a pause
  // inside (1.5 characters are 781 us there).
  uint32_t clock_us = 1000000;
  WireUart a(19200);
  Rp2040Line b(19200, clock_us);
  b.tx_fifo = 0;
  UARTBridgePipe pipe(&a, &b, block_buffers[0]);
  const WakeGuard guard{&pipe};
  pipe.set_from_kind(WIRE_END);
  pipe.set_to_kind(WIRE_END);
  pipe.setup();
  a.receive(64);
  for (int pass = 0; pass < 100; pass++) {
    loop_pass(pipe, nullptr, clock_us, 1000);
  }
  ASSERT_EQ(b.joined(), frame(64));
  EXPECT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.longest_pause_us(), 0u);
}

TEST(UARTBridge, PushedBlockGoesOutWholeToALineThatCannotReportItsRoom) {
  // A pushed block has no driver buffer to wait in. It goes out in one write, so a second push right after it fits
  // behind it and is not dropped.
  Link<VirtualEnd, WireUart> link(0, 115200, TO_WIRE);
  auto &[a, b, pipe] = link;
  const auto first = frame(256);
  const auto second = frame(100, 0x80);
  a.inject_rx(first.data(), first.size());
  a.inject_rx(second.data(), second.size());
  ASSERT_FALSE(b.writes.empty());
  EXPECT_EQ(b.writes[0], first);
  // The second block waits for the line and a frame gap: 256 characters of 87 us, then 1750 us.
  for (uint32_t t = 1000000; poll_at(pipe, t) && t < 2000000; t += PASS_US) {
  }
  std::vector<uint8_t> both(first);
  both.insert(both.end(), second.begin(), second.end());
  EXPECT_EQ(b.joined(), both);
}

TEST(UARTBridge, BothWaysAtOnceLoseNothingOnLinesThatCannotReportTheirRoom) {
  // Two RP2040 UARTs at 9600 baud stream 2000 bytes at each other at the same time. One write of a whole 256-byte block
  // would block for 233 ms, while 224 bytes come in at the other end. Paced, both directions get every byte and finish
  // within a character of each other.
  uint32_t clock_us = 1000000;
  Rp2040Line a(9600, clock_us);
  Rp2040Line b(9600, clock_us);
  UARTBridgePipe ab(&a, &b, block_buffers[0]);
  UARTBridgePipe ba(&b, &a, block_buffers[1]);
  const WakeGuard guard_ab{&ab};
  const WakeGuard guard_ba{&ba};
  for (UARTBridgePipe *pipe : {&ab, &ba}) {
    pipe->set_from_kind(WIRE_END);
    pipe->set_to_kind(WIRE_END);
    pipe->setup();
  }
  const uint32_t start_us = clock_us;
  size_t heard = 0;
  // 2000 characters of 1042 us take 2.1 s; 3 s leave time for the last block.
  while (clock_us < start_us + 3000000) {
    // Each sender puts one byte per character on its line.
    for (; heard < 2000 && start_us + (heard + 1) * a.char_us <= clock_us; heard++) {
      a.hear(static_cast<uint8_t>(heard));
      b.hear(static_cast<uint8_t>(heard));
    }
    loop_pass(ab, &ba, clock_us);
  }
  EXPECT_EQ(a.lost, 0u);
  EXPECT_EQ(b.lost, 0u);
  EXPECT_EQ(b.joined(), frame(2000));
  EXPECT_EQ(a.joined(), frame(2000));
  const uint32_t a_end = a.on_line_us.back();
  const uint32_t b_end = b.on_line_us.back();
  EXPECT_LE(std::max(a_end, b_end) - std::min(a_end, b_end), a.char_us);
}

// A bridge between two virtual ends, set up. Each pipe writes a pushed block straight through, so neither has a buffer.
struct VirtualBridge {
  VirtualBridge() {
    this->bridge.set_virtual(0, &this->a);
    this->bridge.set_virtual(1, &this->b);
    this->bridge.setup();
  }

  VirtualEnd a;
  VirtualEnd b;
  UARTBridge bridge{&a, &b, nullptr, nullptr};
};

TEST(UARTBridge, TwoVirtualEndsNeedNoLoop) {
  VirtualBridge link;
  auto &[a, b, bridge] = link;
  EXPECT_TRUE(bridge.is_idle());
  const auto request = frame(8);
  a.inject_rx(request.data(), request.size());
  ASSERT_EQ(b.writes.size(), 1u);
  EXPECT_EQ(b.writes[0], request);
  const auto reply = frame(255, 0x40);
  b.inject_rx(reply.data(), reply.size());
  ASSERT_EQ(a.writes.size(), 1u);
  EXPECT_EQ(a.writes[0], reply);
}

TEST(UARTBridge, PushForAVirtualDestinationThatIsNotConnectedIsDropped) {
  VirtualBridge link;
  auto &[a, b, bridge] = link;
  b.connected = false;
  const auto request = frame(8);
  a.inject_rx(request.data(), request.size());
  EXPECT_TRUE(b.writes.empty());
}

TEST(UARTBridge, HardwareEndKeepsTheLoop) {
  WireUart a(9600);
  VirtualEnd b;
  UARTBridge bridge(&a, &b, block_buffers[0], block_buffers[1]);
  bridge.set_wire(0);
  bridge.set_virtual(1, &b);
  bridge.setup();
  EXPECT_FALSE(bridge.is_idle());
}

}  // namespace esphome::uart::testing

#endif  // USE_HOST
