#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "esphome/components/tuya/tuya_low_power.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

// Drives whole frames through TuyaLowPowerUART with the low_power protocol: handshake, write queue and recovery.
namespace esphome::tuya::testing {

namespace {

struct Frame {
  uint8_t version;
  uint8_t command;
  std::vector<uint8_t> payload;
};

std::vector<uint8_t> encode(const Frame &f) {
  std::vector<uint8_t> out{0x55,
                           0xAA,
                           f.version,
                           f.command,
                           static_cast<uint8_t>(f.payload.size() >> 8),
                           static_cast<uint8_t>(f.payload.size())};
  out.insert(out.end(), f.payload.begin(), f.payload.end());
  uint8_t sum = 0;
  for (uint8_t b : out)
    sum += b;
  out.push_back(sum);
  return out;
}

std::vector<uint8_t> bytes(const std::string &s) { return {s.begin(), s.end()}; }

class MockUART : public uart::UARTComponent {
 public:
  std::vector<uint8_t> rx;
  std::vector<uint8_t> tx;

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }
  size_t available() override { return this->rx.size(); }
  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty())
      return false;
    *data = this->rx.front();
    return true;
  }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  bool is_connected() override { return this->connected; }
  bool connected{true};
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32) || defined(USE_LIBRETINY)
  void load_settings(bool dump_config) override {}
#endif

  // The frames sent since the last call
  std::vector<Frame> sent() {
    std::vector<Frame> frames;
    size_t i = 0;
    while (i + 7 <= this->tx.size()) {
      const size_t len = (this->tx[i + 4] << 8) | this->tx[i + 5];
      if (this->tx[i] != 0x55 || this->tx[i + 1] != 0xAA || i + 7 + len > this->tx.size())
        break;
      frames.push_back({this->tx[i + 2], this->tx[i + 3], {this->tx.begin() + i + 6, this->tx.begin() + i + 6 + len}});
      i += 7 + len;
    }
    this->tx.clear();
    return frames;
  }
};

class TuyaLowPowerFrames : public ::testing::Test {
 protected:
  void SetUp() override {
    this->tuya_.set_uart_parent(&this->uart_);
    this->tuya_.add_on_mcu_ready_callback([this]() { this->ready_count_++; });
    this->step_(0);
    this->tuya_.setup();
  }

  // The network status interval (id 0) must not outlive this TuyaLowPowerUART into a later test
  void TearDown() override {
    App.scheduler.cancel_interval(&this->tuya_, uint32_t{0});
    App.scheduler.call(millis());
  }

  // One loop pass at loop time now. Commands keep a 10 ms gap measured with millis(), so wait that long first.
  void step_(uint32_t now) {
    std::this_thread::sleep_for(std::chrono::milliseconds(12));
    LoopBlockingGuard{nullptr, nullptr, now};
    this->tuya_.loop();
  }

  void receive_(uint32_t now, const Frame &frame) {
    const auto raw = encode(frame);
    this->uart_.rx.insert(this->uart_.rx.end(), raw.begin(), raw.end());
    this->step_(now);
  }

  // Product info of a version-0 or version-3 MCU, after the module asked for it
  void handshake_(uint8_t version) {
    auto sent = this->uart_.sent();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].command, 0x01);
    this->receive_(100, {version, 0x01, bytes(R"({"p":"abcdefgh","v":"1.0.0"})")});
    this->step_(110);
  }

  // A version-3 MCU in sync after its full status at 300
  void synchronize_v3_() {
    this->handshake_(3);
    this->uart_.sent();
    this->receive_(200, {0x03, 0x02, {}});
    this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
    this->step_(800);
    this->uart_.sent();
    ASSERT_EQ(this->ready_count_, 1);
  }

  // A synchronized version-3 MCU restarts at 1000 and sends its full status again (only datapoint 2) at 1200
  void restart_v3_() {
    this->receive_(1000, {0x03, 0x00, {0x00}});
    this->step_(1010);
    this->uart_.sent();
    this->receive_(1100, {0x03, 0x02, {}});
    this->receive_(1200, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
    this->step_(1700);
    this->uart_.sent();
  }

  MockUART uart_;
  TuyaLowPowerUART tuya_;
  int ready_count_{0};
};

// A wake line that only records its level
class FakePin final : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override { this->level = value; }
  bool level{false};
};

// The module with a wake line: commands to a silent MCU wait for a wake pulse (50 ms) that runs in real time.
class TuyaLowPowerWakeFrames : public TuyaLowPowerFrames {
 protected:
  static constexpr uint32_t PULSE_MS = 50;

  void SetUp() override {
    this->tuya_.set_mcu_wake_pin(&this->pin_);
    TuyaLowPowerFrames::SetUp();
    // The product query waits for the wake pulse of setup()
    this->finish_pulse_(0);
  }

  void finish_pulse_(uint32_t now) {
    std::this_thread::sleep_for(std::chrono::milliseconds(PULSE_MS + 10));
    this->step_(now);
  }

  // In sync; the MCU then falls asleep
  void synchronize_asleep_v3_() {
    this->synchronize_v3_();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }

  FakePin pin_;
};

}  // namespace

TEST_F(TuyaLowPowerFrames, VersionZeroRecoversAfterAckTimeout) {
  this->handshake_(0);
  // The host build is online, so the module reports "connected to the cloud"
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x02);
  EXPECT_EQ(sent[0].payload, std::vector<uint8_t>{0x04});

  // No ACK: after the timeout the module asks for the product info directly, 500 ms later
  this->step_(110 + 1500);
  EXPECT_TRUE(this->uart_.sent().empty());
  EXPECT_TRUE(this->tuya_.status_has_warning());
  this->step_(110 + 1500 + 500);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x01);

  // The MCU answers: the network state goes out again and its ACK ends the recovery
  this->receive_(2200, {0x00, 0x01, bytes(R"({"p":"abcdefgh","v":"1.0.0"})")});
  this->step_(2210);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x02);
  this->receive_(2300, {0x00, 0x02, {}});
  EXPECT_TRUE(this->uart_.sent().empty());
  EXPECT_TRUE(this->tuya_.status_has_warning());  // Until the full status is in

  // The full status follows as CMD05 reports; the MCU is ready once they have been quiet for 500 ms
  this->receive_(2400, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x01}});
  EXPECT_EQ(this->uart_.sent().size(), 1u);  // its ACK
  this->step_(2899);
  EXPECT_EQ(this->ready_count_, 0);
  this->step_(2900);
  EXPECT_EQ(this->ready_count_, 1);
  EXPECT_FALSE(this->tuya_.status_has_warning());
}

TEST_F(TuyaLowPowerFrames, VersionThreeWriteIsAnsweredOnlyByAReportOfItsDatapoint) {
  this->synchronize_v3_();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(900);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  this->tuya_.set_integer_datapoint_value(2, 7);
  // The MCU pushes a change of another datapoint: the write still waits for its answer, so the next one waits too
  this->receive_(950, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x09}});
  this->step_(1500);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->receive_(1600, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->step_(2200);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload[0], 0x02);
}

// A frame of another version is rejected, so a real frame inside it is still found
TEST_F(TuyaLowPowerFrames, FrameOfAnotherVersionIsSearchedForFrames) {
  this->uart_.sent();
  this->receive_(100, {0x01, 0x05, encode({0x00, 0x01, bytes(R"({"p":"abcdefgh","v":"1.0.0"})")})});
  this->step_(110);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x02);
}

TEST_F(TuyaLowPowerFrames, VersionZeroAcksOnlyValidReports) {
  this->handshake_(0);
  this->uart_.sent();
  // A bitmask datapoint must be 1, 2 or 4 bytes: the whole frame gets no ACK
  this->receive_(200, {0x00, 0x05, {0x07, 0x05, 0x00, 0x03, 0x01, 0x02, 0x03}});
  EXPECT_TRUE(this->uart_.sent().empty());
  // Each datapoint of a valid report is acknowledged on its own
  this->receive_(300, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x01, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 2u);
  EXPECT_EQ(sent[0].command, 0x05);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x00, 0x01}));
  EXPECT_EQ(sent[1].payload, (std::vector<uint8_t>{0x00, 0x02}));
}

TEST_F(TuyaLowPowerFrames, VersionThreeHandshakeAndWrites) {
  this->handshake_(3);
  // Version 3: CMD02 is the empty working-mode query; its answer may carry two pin bytes
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x02);
  EXPECT_TRUE(sent[0].payload.empty());
  this->receive_(200, {0x03, 0x02, {0x0E, 0x0F}});
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 2u);
  EXPECT_EQ(sent[0].command, 0x03);
  EXPECT_EQ(sent[1].command, 0x08);

  // The full status arrives: the MCU is ready, once
  this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(800);  // The status is complete once its frames have been quiet for 500 ms
  EXPECT_EQ(this->ready_count_, 1);

  // Two writes: the second waits until the MCU's CMD07 confirms the first
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(1400);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x01}));
  this->step_(1500);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->receive_(1600, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->step_(1610);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload[0], 0x02);
  this->receive_(1700, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x07}});
  EXPECT_EQ(this->ready_count_, 1);

  // A restarted MCU gets the working-mode handshake again
  this->receive_(1800, {0x03, 0x00, {0x00}});
  this->step_(1810);
  bool mode_query = false;
  for (const auto &f : this->uart_.sent())
    mode_query |= f.command == 0x02;
  EXPECT_TRUE(mode_query);
}

TEST_F(TuyaLowPowerFrames, VersionThreeWriteWithoutReportNeedsNoResync) {
  this->handshake_(3);
  this->uart_.sent();
  this->receive_(200, {0x03, 0x02, {}});
  this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(800);  // The status is complete once its frames have been quiet for 500 ms
  this->uart_.sent();

  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  // A second write waits while the first one waits for its report
  this->tuya_.set_integer_datapoint_value(2, 9);
  this->step_(1500);
  EXPECT_TRUE(this->uart_.sent().empty());
  // MCU firmware 1.0.9 applies some writes without a CMD07: the module asks for the state, no product query
  this->step_(1400 + 1500);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
  // The answer shows the new value; the waiting write goes out once the status series has been quiet
  this->receive_(3000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(3010);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->step_(3510);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload[0], 0x02);
  EXPECT_EQ(this->ready_count_, 1);
}

TEST_F(TuyaLowPowerFrames, VersionThreeSlowStatusAfterUnreportedWriteKeepsPolling) {
  this->handshake_(3);
  this->uart_.sent();
  this->receive_(200, {0x03, 0x02, {}});
  this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(800);
  this->uart_.sent();

  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  this->step_(1400 + 1500);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
  // The answer to that CMD08 comes more than 3 s after the write: still a reply, not a report of the MCU's own
  this->receive_(4500, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(5000);
  this->uart_.sent();
  // So the module keeps asking for the status, 60 s after that answer
  this->step_(4500 + 60000);
  this->step_(4500 + 60010);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerFrames, VersionThreeStatusInSeveralFramesIsCompleteWhenQuiet) {
  this->handshake_(3);
  this->uart_.sent();
  this->receive_(200, {0x03, 0x02, {}});
  // MCU firmware 1.0.9 answers CMD08 with three CMD07 frames and a CMD25 between them
  this->receive_(300, {0x03, 0x07, {0x1F, 0x00, 0x00, 0x04, 0x06, 0x00, 0x00, 0xC8}});
  this->receive_(310, {0x03, 0x25, {}});
  this->receive_(320, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x03, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00}});
  EXPECT_EQ(this->ready_count_, 0);
  this->receive_(330, {0x03, 0x07, {0x14, 0x01, 0x00, 0x01, 0x00}});
  this->step_(829);
  EXPECT_EQ(this->ready_count_, 0);
  this->step_(830);
  EXPECT_EQ(this->ready_count_, 1);
}

TEST_F(TuyaLowPowerFrames, MalformedReportLeavesAnOverdueWriteToTheStatusQuery) {
  this->handshake_(3);
  this->uart_.sent();
  this->receive_(200, {0x03, 0x02, {}});
  this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(800);
  this->uart_.sent();

  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  // Once the write is overdue, a CMD07 with an unknown datapoint type arrives: it must not end the write's wait
  // without the status query that follows a write without a report
  this->receive_(1400 + 1500, {0x03, 0x07, {0x01, 0x07, 0x00, 0x01, 0x00}});
  this->step_(1400 + 1510);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerFrames, VersionThreeLateAnswerToAStatusPollKeepsPolling) {
  this->handshake_(3);
  this->uart_.sent();
  this->receive_(200, {0x03, 0x02, {}});
  this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(800);
  this->uart_.sent();

  // The status poll 60 s after the handshake's query; it is queued, then sent
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
  // No answer within the ACK timeout; it comes much later
  this->step_(200 + 61600);
  this->receive_(200 + 65000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->uart_.sent();
  // It answered the poll, so the module keeps polling
  this->step_(200 + 65000 + 60000);
  this->step_(200 + 65000 + 60010);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerFrames, VersionThreeReportLongAfterAnUnansweredPollIsItsOwn) {
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  // The poll is never answered; much later the MCU reports a change on its own
  this->step_(200 + 61600);
  this->step_(200 + 61700);  // The loop runs on after the poll is given up on
  this->receive_(200 + 90000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->uart_.sent();
  // It pushes changes: the status polls stop
  this->step_(200 + 90000 + 60000);
  this->step_(200 + 90000 + 60010);
  EXPECT_TRUE(this->uart_.sent().empty());
}

TEST_F(TuyaLowPowerWakeFrames, WakePulseRunsTheLoopWithoutItsInterval) {
  // The pulse of setup() is over
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
  EXPECT_FALSE(this->pin_.level);
  this->synchronize_asleep_v3_();
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(1400);
  EXPECT_TRUE(this->pin_.level);
  EXPECT_TRUE(HighFrequencyLoopRequester::is_high_frequency());
  this->finish_pulse_(1410);
  EXPECT_FALSE(this->pin_.level);
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
}

TEST_F(TuyaLowPowerWakeFrames, WriteGoesOutBetweenTheReportsThatAnswerTheWakePulse) {
  this->synchronize_asleep_v3_();
  // The MCU sleeps; the write needs a wake pulse
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  EXPECT_TRUE(this->uart_.sent().empty());
  // The MCU reports on every wake, before the pulse is over
  this->receive_(1410, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00}});
  EXPECT_TRUE(this->uart_.sent().empty());
  // The write does not wait for these reports to end, after which the MCU would sleep again
  this->finish_pulse_(1420);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x01}));
}

TEST_F(TuyaLowPowerFrames, WriteBackToTheOldValueWhileTheFirstIsSentGoesOut) {
  this->synchronize_v3_();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x01}));
  // The stored value is still off, but the write that switches on has not been reported yet
  this->tuya_.set_boolean_datapoint_value(1, false);
  this->step_(1500);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->receive_(1600, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->step_(1610);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x00}));
}

TEST_F(TuyaLowPowerFrames, VersionZeroWriteBackToTheOldValueWhileTheFirstIsSentGoesOut) {
  this->handshake_(0);
  this->uart_.sent();
  this->receive_(200, {0x00, 0x02, {}});
  this->receive_(300, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->step_(800);
  this->uart_.sent();
  ASSERT_EQ(this->ready_count_, 1);
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x09);
  // Acknowledged but not reported yet: off is still the stored value
  this->receive_(1450, {0x00, 0x09, {}});
  this->tuya_.set_boolean_datapoint_value(1, false);
  this->step_(1500);
  EXPECT_TRUE(this->uart_.sent().empty());
  // A version-0 write ends once the reports after it have been quiet for 500 ms
  this->receive_(1600, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x01}});
  std::vector<uint8_t> writes;
  for (uint32_t now : {1610, 2110, 2120}) {
    this->step_(now);
    for (const auto &f : this->uart_.sent()) {
      if (f.command == 0x09)
        writes = f.payload;
    }
  }
  EXPECT_EQ(writes, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x00}));
}

TEST_F(TuyaLowPowerFrames, VersionZeroWriteBackAfterAnUnreportedWriteGoesOut) {
  this->handshake_(0);
  this->uart_.sent();
  this->receive_(200, {0x00, 0x02, {}});
  this->receive_(300, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->step_(800);
  this->uart_.sent();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  // Acknowledged and quiet, but never reported: the stored value is still off
  this->receive_(1450, {0x00, 0x09, {}});
  this->step_(1960);
  this->uart_.sent();
  this->tuya_.set_boolean_datapoint_value(1, false);
  this->step_(1970);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x00}));
}

TEST_F(TuyaLowPowerFrames, VersionZeroWriteTheMcuNeverReportsStopsWaiting) {
  this->handshake_(0);
  this->uart_.sent();
  this->receive_(200, {0x00, 0x02, {}});
  this->receive_(300, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->step_(800);
  this->uart_.sent();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  int published = 0;
  this->tuya_.register_listener(1, [&published](const TuyaDatapoint &) { published++; });
  published = 0;  // Registering publishes the known value
  this->receive_(1450, {0x00, 0x09, {}});
  // The write went out at once, at loop time 800
  this->step_(800 + 12000 - 10);
  EXPECT_EQ(published, 0);
  // The MCU rejected the write without a report: its entities get off back, and setting it again sends nothing
  this->step_(800 + 12000);
  EXPECT_EQ(published, 1);
  this->uart_.sent();
  this->tuya_.set_boolean_datapoint_value(1, false);
  this->step_(1400 + 12010);
  EXPECT_TRUE(this->uart_.sent().empty());
}

TEST_F(TuyaLowPowerFrames, VersionZeroUnreportedWriteOfAnMcuOutOfSyncWaitsForTheResync) {
  this->handshake_(0);
  this->uart_.sent();
  this->receive_(200, {0x00, 0x02, {}});
  this->receive_(300, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->step_(800);
  this->uart_.sent();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  int published = 0;
  this->tuya_.register_listener(1, [&published](const TuyaDatapoint &) { published++; });
  published = 0;  // Registering publishes the known value
  // The write went out at loop time 800. No ACK: the module is out of sync when its report time is over
  for (uint32_t now = 2000; now <= 800 + 12000; now += 1000)
    this->step_(now);
  EXPECT_EQ(published, 0);
  // The MCU is back, and its status has no report of the write: the entities go back to off
  this->uart_.sent();
  this->receive_(13000, {0x00, 0x01, bytes(R"({"p":"abcdefgh","v":"1.0.0"})")});
  this->step_(13010);
  this->receive_(13100, {0x00, 0x02, {}});
  this->receive_(13200, {0x00, 0x05, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(13700);
  this->step_(13710);
  EXPECT_EQ(published, 1);
}

TEST_F(TuyaLowPowerFrames, VersionZeroReportOfAnotherWriteKeepsAnUnreportedWriteWaiting) {
  this->handshake_(0);
  this->uart_.sent();
  this->receive_(200, {0x00, 0x02, {}});
  this->receive_(300, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(800);
  this->uart_.sent();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  this->receive_(1450, {0x00, 0x09, {}});
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(1960);
  this->step_(1970);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].payload[0], 0x02);
  // Only the second write is reported: datapoint 1 still stores off, but its write still waits for a report
  this->receive_(2000, {0x00, 0x09, {}});
  this->receive_(2010, {0x00, 0x05, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x07}});
  this->step_(2520);
  this->uart_.sent();
  this->tuya_.set_boolean_datapoint_value(1, false);
  this->step_(2530);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x00}));
}

TEST_F(TuyaLowPowerFrames, VersionThreeWriteBackDuringTheFallbackStatusQueryGoesOut) {
  this->synchronize_v3_();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  this->step_(1400 + 1500);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
  // The status query is on the wire; the write that switches on has not been reported yet
  this->tuya_.set_boolean_datapoint_value(1, false);
  this->receive_(3000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->step_(3010);
  this->step_(3510);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x00}));
}

TEST_F(TuyaLowPowerFrames, StatusPollAfterAWriteDoesNotRepeatIt) {
  this->synchronize_v3_();
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->step_(1400);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  this->receive_(1500, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->step_(1510);
  this->uart_.sent();
  // The next status poll is on the wire; the value it is asked for is already the MCU's
  this->step_(1400 + 60000);
  this->step_(1400 + 60010);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->receive_(61500, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->step_(62100);
  EXPECT_TRUE(this->uart_.sent().empty());
}

TEST_F(TuyaLowPowerFrames, QueuedWritesKeepForcedOnesAndTheirOrder) {
  this->synchronize_v3_();
  // Datapoint 2 is on the wire; the writes to datapoint 1 wait behind it
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->tuya_.set_boolean_datapoint_value(1, false);  // replaces the queued write
  this->tuya_.force_set_boolean_datapoint_value(1, true);
  this->tuya_.set_boolean_datapoint_value(1, false);  // stays behind the forced write
  this->step_(1400);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].payload[0], 0x02);
  std::vector<uint8_t> values;
  uint32_t now = 1500;
  for (uint8_t reported : {0x07, 0x00, 0x01, 0x00}) {
    if (reported == 0x07) {
      this->receive_(now, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x07}});
    } else {
      this->receive_(now, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, reported}});
    }
    this->step_(now + 10);
    now += 100;
    for (const auto &f : this->uart_.sent())
      values.push_back(f.payload.back());
  }
  EXPECT_EQ(values, (std::vector<uint8_t>{0x00, 0x01, 0x00}));
}

TEST_F(TuyaLowPowerFrames, VersionZeroQueuedWritesKeepForcedOnesAndTheirOrder) {
  this->handshake_(0);
  this->uart_.sent();
  this->receive_(200, {0x00, 0x02, {}});
  this->receive_(300, {0x00, 0x05, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(800);
  this->uart_.sent();
  ASSERT_EQ(this->ready_count_, 1);
  // Datapoint 2 is on the wire; the writes to datapoint 1 wait behind it
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->tuya_.force_set_boolean_datapoint_value(1, true);
  this->tuya_.set_boolean_datapoint_value(1, false);  // stays behind the forced write
  // Each write is acknowledged, then reported; it ends once the reports have been quiet for 500 ms
  std::vector<std::vector<uint8_t>> writes;
  uint32_t now = 1000;
  for (const std::vector<uint8_t> &report :
       {std::vector<uint8_t>{0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x07},
        std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x01}, std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x00}}) {
    this->step_(now);
    for (const auto &f : this->uart_.sent()) {
      if (f.command == 0x09)
        writes.push_back(f.payload);
    }
    this->receive_(now + 50, {0x00, 0x09, {}});
    this->receive_(now + 100, {0x00, 0x05, report});
    now += 700;
  }
  this->step_(now);
  this->uart_.sent();
  ASSERT_EQ(writes.size(), 3u);
  EXPECT_EQ(writes[0][0], 0x02);
  EXPECT_EQ(writes[1], (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x01}));
  EXPECT_EQ(writes[2], (std::vector<uint8_t>{0x01, 0x01, 0x00, 0x01, 0x00}));
}

TEST_F(TuyaLowPowerFrames, FullQueueRepublishesTheDatapoint) {
  this->synchronize_v3_();
  int published = 0;
  this->tuya_.register_listener(1, [&published](const TuyaDatapoint &) { published++; });
  published = 0;  // Registering publishes the known value
  // The first one is sent; forced writes are not merged, so 32 wait and fill the queue
  for (uint32_t value = 0; value < 33; value++)
    this->tuya_.force_set_integer_datapoint_value(2, value);
  // A write that does not fit is not sent: its entities get the MCU's value back
  this->tuya_.set_boolean_datapoint_value(1, true);
  App.scheduler.call(millis());
  EXPECT_EQ(published, 1);
}

TEST_F(TuyaLowPowerWakeFrames, ReportsAnsweringAWakePulseKeepTheStatusPolls) {
  this->synchronize_asleep_v3_();
  // Long after the last poll, a write wakes the MCU; it reports before the pulse is over
  this->step_(10000);
  this->tuya_.set_boolean_datapoint_value(1, true);
  this->receive_(10010, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->finish_pulse_(10020);
  ASSERT_EQ(this->uart_.sent().size(), 1u);
  this->receive_(10100, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x01}});
  this->step_(10110);
  this->uart_.sent();
  // These were answers, not reports the MCU sends on its own: the status poll still runs
  this->step_(10020 + 60000);
  this->finish_pulse_(10020 + 60010);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerFrames, VersionThreeWriteWaitsForTheWholeStatusPoll) {
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
  this->tuya_.set_integer_datapoint_value(2, 7);
  // The poll is answered in two frames: the write waits until they have been quiet for 500 ms
  this->receive_(60300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->step_(60400);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->receive_(60500, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(60990);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->step_(61000);
  this->step_(61010);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
}

TEST_F(TuyaLowPowerFrames, DisconnectedUartSetsAWarning) {
  this->synchronize_v3_();
  EXPECT_FALSE(this->tuya_.status_has_warning());
  this->uart_.connected = false;
  this->step_(1000);
  EXPECT_TRUE(this->tuya_.status_has_warning());
}

TEST_F(TuyaLowPowerFrames, ProductInfoWithoutJsonStartsTheHandshake) {
  this->uart_.sent();
  // Older MCU firmware sends the product ID and the version without JSON
  this->receive_(100, {0x00, 0x01, bytes("p1fiefpamvaqek4u1.0.0")});
  this->step_(110);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x02);  // The network state, not another product query
}

TEST_F(TuyaLowPowerFrames, DisconnectedUartAfterAMalformedProductInfoSetsAWarning) {
  this->uart_.sent();
  this->receive_(100, {0x03, 0x01, bytes("{}")});
  EXPECT_FALSE(this->tuya_.status_has_warning());
  this->uart_.connected = false;
  this->step_(200);
  EXPECT_TRUE(this->tuya_.status_has_warning());
}

TEST_F(TuyaLowPowerFrames, UnansweredPollDoesNotHoldWritesBack) {
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  ASSERT_EQ(this->uart_.sent().size(), 1u);  // CMD08
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(60300);
  this->step_(61700);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->step_(61800);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
}

// The write goes out after the unanswered poll was given up on, then the poll's late full status arrives
class TuyaLowPowerLatePoll : public TuyaLowPowerFrames {
 protected:
  void write_after_abandoned_poll_() {
    this->synchronize_v3_();
    this->step_(200 + 60000);
    this->step_(200 + 60010);
    ASSERT_EQ(this->uart_.sent().size(), 1u);  // CMD08
    this->tuya_.set_integer_datapoint_value(2, 7);
    this->step_(60300);
    this->step_(61700);
    this->step_(61800);
    auto sent = this->uart_.sent();
    ASSERT_EQ(sent.size(), 1u);
    ASSERT_EQ(sent[0].command, 0x06);
    // Datapoint 2 still holds 5: the status from before the write
    this->receive_(62000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  }
};

TEST_F(TuyaLowPowerLatePoll, LateAnswerToAnAbandonedPollDoesNotConfirmAWrite) {
  this->write_after_abandoned_poll_();
  this->step_(63200);
  EXPECT_TRUE(this->uart_.sent().empty());
  // The write is not taken as confirmed: once it is overdue the module asks for the status
  this->step_(63400);
  this->step_(63500);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerLatePoll, LateStatusInSeveralFramesDoesNotConfirmAWrite) {
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  this->uart_.sent();
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(60300);
  this->step_(61700);
  this->step_(61800);
  ASSERT_EQ(this->uart_.sent().size(), 1u);  // CMD06
  // The poll's late status in two frames: the second one holds datapoint 2 with its old value
  this->receive_(62000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->receive_(62050, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(63400);
  this->step_(63500);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerLatePoll, WriteBetweenFramesOfTheLateStatusWaitsUntilItIsQuiet) {
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  ASSERT_EQ(this->uart_.sent().size(), 1u);  // CMD08
  this->step_(61700);
  this->step_(61800);
  // The abandoned poll's late status in two frames; the write is made after the first one
  this->receive_(62000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00}});
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(62010);
  EXPECT_TRUE(this->uart_.sent().empty());
  // The second frame still holds datapoint 2 with its old value; it does not settle the write
  this->receive_(62050, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(62400);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->step_(62520);  // Quiet counts from the second frame
  EXPECT_TRUE(this->uart_.sent().empty());
  // Once the series is quiet, the write goes out and waits for its own report
  this->step_(62560);
  this->step_(62570);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x07}));
}

TEST_F(TuyaLowPowerLatePoll, LateAnswerWhenTheWriteIsOverdueStillAsksForTheStatus) {
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  this->uart_.sent();
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(60300);
  this->step_(61700);
  this->step_(61800);
  ASSERT_EQ(this->uart_.sent().size(), 1u);  // CMD06
  // The late status arrives in the first loop pass after the write's timeout
  this->receive_(63400, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(63500);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerLatePoll, WriteBackAfterTheLatePollAnswerGoesOut) {
  this->write_after_abandoned_poll_();
  // Back to the value the late answer reported, while the first write still waits
  this->tuya_.set_integer_datapoint_value(2, 5);
  this->step_(62100);
  EXPECT_TRUE(this->uart_.sent().empty());
  this->step_(63400);
  this->step_(63500);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  ASSERT_EQ(sent[0].command, 0x08);
  // The MCU took the first write; once its status is quiet, the write back goes out
  this->receive_(63600, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x07}});
  this->step_(64200);
  this->step_(64300);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}));
}

TEST_F(TuyaLowPowerLatePoll, WriteBackFromAListenerOfTheLatePollAnswerGoesOut) {
  // One captured reference, so the listener fits the callback without a heap allocation
  struct {
    TuyaLowPowerUART *tuya;
    bool armed;
    bool written_back;
  } state{&this->tuya_, false, false};
  this->tuya_.register_listener(2, [&state](const TuyaDatapoint &datapoint) {
    // An automation puts the value back as soon as the late answer reports the old one
    if (state.armed && datapoint.value_int == 5 && !std::exchange(state.written_back, true))
      state.tuya->set_integer_datapoint_value(2, 5);
  });
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  this->uart_.sent();
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(60300);
  this->step_(61700);
  this->step_(61800);
  ASSERT_EQ(this->uart_.sent().size(), 1u);  // CMD06
  state.armed = true;
  this->receive_(62000, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  ASSERT_TRUE(state.written_back);
  this->step_(63400);
  this->step_(63500);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  ASSERT_EQ(sent[0].command, 0x08);
  this->receive_(63600, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x07}});
  this->step_(64200);
  this->step_(64300);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}));
}

TEST_F(TuyaLowPowerFrames, StatusIsNotCompleteWhileAReportIsReceived) {
  this->handshake_(3);
  this->uart_.sent();
  this->receive_(200, {0x03, 0x02, {}});
  this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00}});
  // The next report starts before the status is quiet for 500 ms and ends after that
  const auto raw = encode({0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->uart_.rx.insert(this->uart_.rx.end(), raw.begin(), raw.begin() + 4);
  this->step_(790);
  this->step_(810);
  EXPECT_EQ(this->ready_count_, 0);
  this->uart_.rx.insert(this->uart_.rx.end(), raw.begin() + 4, raw.end());
  this->step_(820);
  this->step_(1319);
  EXPECT_EQ(this->ready_count_, 0);
  this->step_(1320);
  EXPECT_EQ(this->ready_count_, 1);
}

TEST_F(TuyaLowPowerFrames, VersionThreeWritesDoNotHoldBackTheStatusPoll) {
  this->synchronize_v3_();
  // A write every 30 s: its replies do not count as the full status
  for (uint32_t at : {30000u, 50000u}) {
    this->step_(at);
    this->tuya_.set_boolean_datapoint_value(1, at == 30000u);
    this->step_(at + 10);
    ASSERT_EQ(this->uart_.sent().size(), 1u);
    this->receive_(at + 100, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, static_cast<uint8_t>(at == 30000u)}});
    this->step_(at + 700);
    this->uart_.sent();
  }
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  const auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerFrames, VersionThreeRestartSetsUpTheChildrenAgain) {
  int initialized = 0;
  this->tuya_.add_on_initialized_callback([&initialized]() { initialized++; });
  this->synchronize_v3_();
  EXPECT_EQ(initialized, 1);
  this->restart_v3_();
  EXPECT_EQ(initialized, 2);
  EXPECT_EQ(this->ready_count_, 1);  // on_mcu_ready runs once after boot
}

TEST_F(TuyaLowPowerFrames, ChildrenRestoreTheirValuesBeforeTheRestartReportsOverwriteThem) {
  std::vector<int> reported_at_setup;
  int reported = 0;
  this->tuya_.register_listener(2, [&reported](const TuyaDatapoint &) { reported++; });
  // Like a child entity that saves each reported value and writes its saved value back once set up
  this->tuya_.add_on_initialized_callback([this, &reported, &reported_at_setup]() {
    reported_at_setup.push_back(reported);
    this->tuya_.set_integer_datapoint_value(2, 9);
  });
  // At boot once the MCU's state is known: the reports have told the children their datapoint types
  this->handshake_(3);
  this->receive_(200, {0x03, 0x02, {}});
  this->receive_(300, {0x03, 0x07, {0x01, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  EXPECT_TRUE(reported_at_setup.empty());
  this->uart_.sent();
  this->step_(800);
  this->step_(900);
  EXPECT_EQ(reported_at_setup, (std::vector<int>{1}));
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x06);
  EXPECT_EQ(sent[0].payload, (std::vector<uint8_t>{0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x09}));
  this->receive_(950, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x09}});
  // After an MCU restart before its first report, which would overwrite the saved value
  this->restart_v3_();
  EXPECT_EQ(reported_at_setup, (std::vector<int>{1, 2}));
}

TEST_F(TuyaLowPowerFrames, RepeatedRestartQueuesOneRestartNotice) {
  this->synchronize_v3_();
  this->receive_(1000, {0x03, 0x00, {0x00}});
  this->receive_(1005, {0x03, 0x00, {0x00}});
  // The MCU answers every query, so nothing is dropped by a timeout
  size_t notices = 0;
  std::vector<Frame> replies;
  for (uint32_t now = 1010; now <= 4000; now += 50) {
    this->step_(now);
    for (const auto &reply : std::exchange(replies, {}))
      this->receive_(now + 10, reply);
    for (const auto &frame : this->uart_.sent()) {
      notices += frame.command == 0x13;
      if (frame.command == 0x02)
        replies.push_back({0x03, 0x02, {}});
      if (frame.command == 0x08)
        replies.push_back({0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
    }
  }
  EXPECT_EQ(notices, 1u);
}

TEST_F(TuyaLowPowerFrames, RestartDuringAWriteStartsWithTheWorkingModeQuery) {
  this->synchronize_v3_();
  this->tuya_.set_integer_datapoint_value(2, 7);
  this->step_(1000);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  ASSERT_EQ(sent[0].command, 0x06);
  // The MCU restarts before it reports the write; the write is given up on
  this->receive_(1100, {0x03, 0x00, {0x00}});
  this->step_(2600);
  this->step_(2700);
  sent = this->uart_.sent();
  ASSERT_FALSE(sent.empty());
  EXPECT_EQ(sent[0].command, 0x02);
}

TEST_F(TuyaLowPowerFrames, LongStatusSeriesDoesNotStopThePolling) {
  this->synchronize_v3_();
  this->step_(200 + 60000);
  this->step_(200 + 60010);
  auto sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  ASSERT_EQ(sent[0].command, 0x08);
  // The answer to the poll comes as a series of frames that lasts longer than 3 s
  for (uint32_t now = 60300; now <= 64000; now += 400)
    this->receive_(now, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  this->step_(64600);
  this->uart_.sent();
  this->step_(200 + 120000);
  this->step_(200 + 120010);
  sent = this->uart_.sent();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].command, 0x08);
}

TEST_F(TuyaLowPowerFrames, WriteDroppedOutOfSyncIsRestoredAfterTheResync) {
  this->synchronize_v3_();
  int published = 0;
  this->tuya_.register_listener(1, [&published](const TuyaDatapoint &) { published++; });
  published = 0;  // Registering publishes the known value
  this->receive_(1000, {0x03, 0x00, {0x00}});
  this->step_(1010);
  // Out of sync, nothing is sent: 32 forced writes fill the queue and the next one is dropped
  for (uint32_t value = 0; value < 32; value++)
    this->tuya_.force_set_integer_datapoint_value(2, value);
  this->tuya_.set_boolean_datapoint_value(1, true);
  App.scheduler.call(millis());
  EXPECT_EQ(published, 0);
  this->uart_.sent();
  this->receive_(1100, {0x03, 0x02, {}});
  this->receive_(1200, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05}});
  // The status has no report of datapoint 1; its entities go back to the MCU's value once the writes are done
  uint32_t now = 1700;
  for (uint8_t value = 0; value < 32; value++, now += 600) {
    this->step_(now);
    this->receive_(now + 50, {0x03, 0x07, {0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, value}});
  }
  EXPECT_EQ(published, 0);
  this->step_(now + TuyaLowPowerSession::REPORT_TIMEOUT_MS);
  EXPECT_EQ(published, 1);
}

}  // namespace esphome::tuya::testing
