#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <tuple>
#include <vector>

#include "esphome/components/tuya/tuya_uart.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::tuya::testing {

namespace {

constexpr uint8_t HEARTBEAT = 0x00;
constexpr uint8_t PRODUCT_QUERY = 0x01;
constexpr uint8_t CONF_QUERY = 0x02;
constexpr uint8_t WIFI_STATE = 0x03;
constexpr uint8_t DATAPOINT_DELIVER = 0x06;
constexpr uint8_t DATAPOINT_REPORT = 0x07;
constexpr uint8_t DATAPOINT_QUERY = 0x08;
constexpr uint8_t DATAPOINT_REPORT_SYNC = 0x22;
constexpr uint8_t MISSED_HEARTBEATS = 2;
// Exit code of a death-test child that ran to its end without a failed check; the host restart exits with 0
constexpr int NO_REBOOT_EXIT = 42;
constexpr uint32_t REPLY_TIMEOUT_MS = 1000;
constexpr uint32_t COMMAND_DELAY_MS = 10;
constexpr uint32_t HEARTBEAT_TIMEOUT_ID = 0;
constexpr uint32_t WIFI_STATUS_INTERVAL_ID = 1;
constexpr uint32_t DATAPOINT_DUMP_TIMEOUT_ID = 2;
constexpr uint32_t INIT_RETRY_INTERVAL_ID = 4;
constexpr uint8_t MODULE_VERSION = 0x00;
constexpr uint8_t MCU_VERSION = 0x03;

using Bytes = std::vector<uint8_t>;

// UART with an in-memory receive queue and a record of the bytes written
class RecordingUARTComponent : public uart::UARTComponent {
 public:
  Bytes rx;
  Bytes tx;

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }

  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }

  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty())
      return false;
    *data = this->rx.front();
    return true;
  }

  size_t available() override { return this->rx.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

Bytes frame(uint8_t cmd, const Bytes &payload, uint8_t version = MCU_VERSION) {
  Bytes out{0x55, 0xAA, version, cmd, static_cast<uint8_t>(payload.size() >> 8), static_cast<uint8_t>(payload.size())};
  out.insert(out.end(), payload.begin(), payload.end());
  uint8_t checksum = 0;
  for (uint8_t b : out)
    checksum += b;
  out.push_back(checksum);
  return out;
}

// Number of times the frame occurs in the bytes
size_t occurrences(const Bytes &bytes, const Bytes &wanted) {
  size_t found = 0;
  auto it = bytes.begin();
  while ((it = std::search(it, bytes.end(), wanted.begin(), wanted.end())) != bytes.end()) {
    found++;
    it += wanted.size();
  }
  return found;
}

}  // namespace

// Friend of TuyaUART. The reply wait of 1 s is not run: the time of the last send is moved back.
class TuyaWatchdogTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_uart_parent(&this->uart_);
    this->sut_.set_mcu_watchdog(MISSED_HEARTBEATS);
  }

  // the heartbeat timers capture &sut_
  void TearDown() override {
    App.scheduler.cancel_timeout(&this->sut_, HEARTBEAT_TIMEOUT_ID);
    App.scheduler.cancel_interval(&this->sut_, INIT_RETRY_INTERVAL_ID);
    App.scheduler.cancel_interval(&this->sut_, WIFI_STATUS_INTERVAL_ID);
    App.scheduler.cancel_timeout(&this->sut_, DATAPOINT_DUMP_TIMEOUT_ID);
    App.scheduler.call(millis());
    App.scheduler.trim_freelist();
  }

  // The initialization is over, the watchdog is armed
  void initialized_() {
    this->sut_.init_state_ = TuyaInitState::INIT_DONE;
    this->sut_.working_mode_received_ = true;
  }

  void loop_() {
    LoopBlockingGuard guard(nullptr, nullptr, millis());
    this->sut_.loop();
  }

  // A frame from the MCU
  void mcu_(uint8_t cmd, const Bytes &payload) {
    Bytes in = frame(cmd, payload);
    this->uart_.rx.insert(this->uart_.rx.end(), in.begin(), in.end());
    this->loop_();
  }

  // The next command is written at once
  void allow_send_() { this->sut_.last_command_timestamp_ = millis() - COMMAND_DELAY_MS - 1; }

  void send_heartbeat_() {
    this->allow_send_();
    this->sut_.send_empty_command_(TuyaCommandType::HEARTBEAT);
  }

  // The last step of the initialization: the datapoint query is on the wire
  void send_datapoint_query_() {
    this->sut_.init_state_ = TuyaInitState::INIT_DATAPOINT;
    this->allow_send_();
    this->sut_.send_empty_command_(TuyaCommandType::DATAPOINT_QUERY);
  }

  // A frame from the MCU; what it starts is written at once
  void answer_(uint8_t cmd, const Bytes &payload) {
    this->allow_send_();
    this->mcu_(cmd, payload);
  }

  // The whole initialization against an MCU that answers every step
  void run_init_(bool heartbeat, bool datapoint_query = true) {
    this->allow_send_();
    this->sut_.setup();
    if (heartbeat) {
      // the timer of the first heartbeat
      this->sut_.send_heartbeat_();
      this->answer_(HEARTBEAT, {0x00});
    }
    this->answer_(PRODUCT_QUERY, {'p'});
    if (heartbeat)
      this->answer_(CONF_QUERY, {});
    // the tick of the status timer
    this->allow_send_();
    this->sut_.send_wifi_status_();
    this->answer_(WIFI_STATE, {});
    // without the query the reply to the WiFi status was the last step
    if (datapoint_query)
      this->answer_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  }

  // The product query step, after the first heartbeat reply
  void product_step_() { this->sut_.init_state_ = TuyaInitState::INIT_PRODUCT; }
  // The WiFi status step, after the working mode reply: the watchdog is armed
  void wifi_step_() {
    this->sut_.init_state_ = TuyaInitState::INIT_WIFI;
    this->sut_.working_mode_received_ = true;
  }

  // A reply wait whose command is no longer in the queue
  void orphan_reply_wait_() { this->sut_.expected_response_ = TuyaCommandType::HEARTBEAT; }
  // the last unanswered datapoint query was ms ago
  void age_query_miss_(uint32_t ms) { this->sut_.datapoint_query_miss_time_ = millis() - ms; }
  // the reply to the query after a dropped write came ms ago
  void age_query_answer_(uint32_t ms) { this->sut_.queried_datapoint_answer_time_ = millis() - ms; }
  bool waits_for_reply_() const { return this->sut_.expected_response_.has_value(); }

  // The working mode step: the reply to the working mode query is waited for
  void working_mode_step_() { this->sut_.init_state_ = TuyaInitState::INIT_CONF; }

  // The reply wait of the command sent last is over
  void expire_reply_() {
    this->sut_.last_command_timestamp_ = millis() - REPLY_TIMEOUT_MS - 1;
    this->loop_();
  }

  // The reply wait is over and a timer runs the queue ahead of the read of the loop
  void timer_after_reply_wait_() {
    this->sut_.last_command_timestamp_ = millis() - REPLY_TIMEOUT_MS - 1;
    this->sut_.process_command_queue_();
  }

  // A heartbeat without a reply: sent once more, then dropped
  void heartbeat_without_reply_() {
    this->send_heartbeat_();
    this->expire_reply_();
    this->expire_reply_();
  }

  void heartbeat_with_reply_() {
    this->send_heartbeat_();
    this->mcu_(HEARTBEAT, {0x01});
  }

  // The reply comes to the second send
  void heartbeat_with_late_reply_() {
    this->send_heartbeat_();
    this->expire_reply_();
    this->mcu_(HEARTBEAT, {0x01});
  }

  // Runs the scenario in a child process. A reboot there exits with 0 and would end a test binary without a
  // failure; the child exits with NO_REBOOT_EXIT only at the end of the scenario and without a failed check
  template<typename F> void expect_no_reboot_(F &&scenario) {
    EXPECT_EXIT(
        {
          scenario();
          std::exit(::testing::Test::HasFailure() ? 1 : NO_REBOOT_EXIT);
        },
        ::testing::ExitedWithCode(NO_REBOOT_EXIT), "");
  }

  // A datapoint command that is written at once
  void write_bool_(uint8_t id, bool value) {
    this->allow_send_();
    const uint8_t data = value;
    this->sut_.send_datapoint_command(id, TuyaDatapointType::BOOLEAN, &data, 1);
  }

  // The friendship does not reach the test bodies
  void heartbeat_timer_() { this->sut_.send_heartbeat_(); }
  size_t queued_() const { return this->sut_.command_queue_.size(); }
  // A waiting write of the datapoint with this last payload byte
  bool waits_with_(uint8_t id, uint8_t value) const {
    for (const auto &command : this->sut_.command_queue_) {
      if (command.cmd == TuyaCommandType::DATAPOINT_DELIVER && !command.payload.empty() && command.payload[0] == id)
        return command.payload.back() == value;
    }
    return false;
  }
  uint8_t misses_() const { return this->sut_.heartbeat_misses_; }
  bool heartbeat_missed_() const { return this->sut_.heartbeat_missed_; }
  bool init_failed_() const { return this->sut_.init_failed_; }
  bool init_failure_logged_() const { return this->sut_.init_failure_logged_; }
  // The tick of the status timer
  void status_tick_() {
    this->allow_send_();
    this->sut_.send_wifi_status_();
  }
  bool unarmed_misses_logged_() const { return this->sut_.unarmed_misses_logged_; }
  bool working_mode_received_() const { return this->sut_.working_mode_received_; }
  bool init_done_() const { return this->sut_.init_state_ == TuyaInitState::INIT_DONE; }
  void retry_init_() { this->sut_.retry_init_(); }
  // Whether the init retry timer runs; stops it
  bool init_retry_armed_() { return this->sut_.cancel_interval(INIT_RETRY_INTERVAL_ID); }

  RecordingUARTComponent uart_;
  TuyaUART sut_;
};

TEST_F(TuyaWatchdogTest, UnansweredHeartbeatIsSentTwiceAndCountsOnce) {
  this->initialized_();

  this->heartbeat_without_reply_();

  EXPECT_EQ(occurrences(this->uart_.tx, frame(HEARTBEAT, {}, MODULE_VERSION)), 2U);
  EXPECT_EQ(this->misses_(), 1U);
}

// The first miss is logged also with the watchdog, before the count reaches the reboot
TEST_F(TuyaWatchdogTest, FirstMissIsLoggedUntilTheNextReply) {
  this->initialized_();
  EXPECT_FALSE(this->sut_.status_has_warning());

  this->heartbeat_without_reply_();
  EXPECT_TRUE(this->heartbeat_missed_());
  EXPECT_TRUE(this->sut_.status_has_warning());

  this->heartbeat_with_reply_();
  EXPECT_FALSE(this->heartbeat_missed_());
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// A heartbeat that no sent one waits for is not the reply: the warning stays
TEST_F(TuyaWatchdogTest, UnsolicitedHeartbeatDoesNotEndTheWarning) {
  this->initialized_();
  this->heartbeat_without_reply_();

  this->mcu_(HEARTBEAT, {0x01});
  EXPECT_TRUE(this->heartbeat_missed_());
  EXPECT_TRUE(this->sut_.status_has_warning());

  this->heartbeat_with_reply_();
  EXPECT_FALSE(this->sut_.status_has_warning());
}

TEST_F(TuyaWatchdogTest, FirstReplyTimeoutIsNotAMiss) {
  this->initialized_();
  this->send_heartbeat_();

  this->expire_reply_();

  EXPECT_EQ(this->misses_(), 0U);
}

TEST_F(TuyaWatchdogTest, ReplyToTheSecondSendIsNotAMiss) {
  this->initialized_();
  this->send_heartbeat_();
  this->expire_reply_();

  this->mcu_(HEARTBEAT, {0x01});
  this->expire_reply_();

  EXPECT_EQ(this->misses_(), 0U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(HEARTBEAT, {}, MODULE_VERSION)), 2U);
}

TEST_F(TuyaWatchdogTest, TwoHeartbeatsInARowAnsweredAtTheFirstSendTakeOneMissOff) {
  this->initialized_();
  this->heartbeat_without_reply_();
  ASSERT_EQ(this->misses_(), 1U);

  this->heartbeat_with_reply_();
  EXPECT_EQ(this->misses_(), 1U);
  this->heartbeat_with_reply_();

  EXPECT_EQ(this->misses_(), 0U);
}

TEST_F(TuyaWatchdogTest, AnswerToTheSecondSendTakesNoMissOffAndEndsTheRow) {
  this->initialized_();
  this->heartbeat_without_reply_();

  this->heartbeat_with_reply_();
  this->heartbeat_with_late_reply_();
  this->heartbeat_with_reply_();

  EXPECT_EQ(this->misses_(), 1U);
}

// The host restart ends the process with exit code 0
using TuyaWatchdogDeathTest = TuyaWatchdogTest;

// With a count of 2 a reboot would end the run
TEST_F(TuyaWatchdogDeathTest, McuThatSkipsAHeartbeatNowAndThenIsNotCountedOut) {
  this->initialized_();

  this->expect_no_reboot_([this] {
    for (uint8_t round = 0; round < 5; round++) {
      this->heartbeat_without_reply_();
      EXPECT_EQ(this->misses_(), 1U);
      for (uint8_t i = 0; i < 4; i++)
        this->heartbeat_with_reply_();
      EXPECT_EQ(this->misses_(), 0U);
    }
  });
}

// A heartbeat from the MCU that no sent heartbeat waits for is not an answer
TEST_F(TuyaWatchdogTest, UnsolicitedHeartbeatDoesNotTakeAMissOff) {
  this->initialized_();
  this->heartbeat_without_reply_();

  this->mcu_(HEARTBEAT, {0x01});

  EXPECT_EQ(this->misses_(), 1U);
}

TEST_F(TuyaWatchdogDeathTest, NoRebootBeforeTheWorkingModeReply) {
  ASSERT_FALSE(this->working_mode_received_());

  this->expect_no_reboot_([this] {
    for (uint8_t i = 0; i < MISSED_HEARTBEATS; i++)
      this->heartbeat_without_reply_();
    EXPECT_EQ(this->misses_(), 0U);
  });
}

// The warning of the count before the working mode reply is logged once until an answered heartbeat
TEST_F(TuyaWatchdogDeathTest, CountBeforeTheWorkingModeReplyIsLoggedOnceUntilAnAnswer) {
  this->expect_no_reboot_([this] {
    for (uint8_t i = 0; i < 2 * MISSED_HEARTBEATS; i++)
      this->heartbeat_without_reply_();
    EXPECT_TRUE(this->unarmed_misses_logged_());

    this->heartbeat_with_reply_();

    EXPECT_FALSE(this->unarmed_misses_logged_());
  });
}

// A report of another datapoint is no answer to a datapoint command, which keeps waiting for its own
TEST_F(TuyaWatchdogTest, ReportOfAnotherDatapointDoesNotAnswerACommand) {
  this->initialized_();
  this->write_bool_(1, true);
  ASSERT_EQ(this->queued_(), 1U);

  this->mcu_(DATAPOINT_REPORT, {0x02, 0x01, 0x00, 0x01, 0x01});
  EXPECT_EQ(this->queued_(), 1U);

  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});
  EXPECT_EQ(this->queued_(), 0U);
}

// The parsing ends at an entry it cannot read: the datapoint behind it is not published and answers no command
TEST_F(TuyaWatchdogTest, DatapointBehindABadEntryDoesNotAnswerACommand) {
  this->initialized_();
  unsigned published = 0;
  this->sut_.register_listener(1, [&published](const TuyaDatapoint &) { published++; });
  this->write_bool_(1, true);
  ASSERT_EQ(this->queued_(), 1U);

  // a boolean of two bytes, then the datapoint of the command
  this->mcu_(DATAPOINT_REPORT, {0x02, 0x01, 0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x00, 0x01, 0x01});

  EXPECT_EQ(published, 0U);
  EXPECT_EQ(this->queued_(), 1U);
}

// The value reported last is not an unchanged one while a write of another value is not answered yet
TEST_F(TuyaWatchdogTest, WriteOfTheReportedValueIsSentWhileAnotherWriteWaits) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  this->write_bool_(1, true);
  ASSERT_EQ(this->queued_(), 1U);

  // through the unchanged-value check of the hub
  this->sut_.set_boolean_datapoint_value(1, false);

  EXPECT_EQ(this->queued_(), 2U);
}

// Without a write that waits the value reported last is not sent again
TEST_F(TuyaWatchdogTest, WriteOfTheReportedValueIsNotSentWithoutAWaitingWrite) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});

  this->sut_.set_boolean_datapoint_value(1, false);

  EXPECT_EQ(this->queued_(), 0U);
}

// A second dropped write within the wait for the later frames of a query reply keeps the restore of the first
TEST_F(TuyaWatchdogTest, SecondDroppedWriteKeepsTheRestoreOfTheFirst) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  std::vector<bool> published;
  this->sut_.register_listener(1, [&published](const TuyaDatapoint &dp) { published.push_back(dp.value_bool); });
  published.clear();
  this->write_bool_(1, true);
  this->expire_reply_();
  this->allow_send_();
  this->loop_();
  // the query is answered without datapoint 1
  this->mcu_(DATAPOINT_REPORT, {0x02, 0x01, 0x00, 0x01, 0x01});
  ASSERT_TRUE(published.empty());

  this->write_bool_(3, true);
  this->expire_reply_();
  App.scheduler.call(millis());

  EXPECT_EQ(published, std::vector<bool>{false});
}

// Forced writes are not merged, whatever their type: a cover position or an optimistic fan speed is queued each time
TEST_F(TuyaWatchdogTest, ForcedIntegerWritesOfOneDatapointAreEachQueued) {
  this->initialized_();
  // on the wire
  this->write_bool_(1, true);

  this->sut_.force_set_integer_datapoint_value(2, 10);
  this->sut_.force_set_integer_datapoint_value(2, 20);

  EXPECT_EQ(this->queued_(), 3U);
}

// A newer write is not put ahead of a forced write of its datapoint
TEST_F(TuyaWatchdogTest, WriteAfterAForcedWriteDoesNotReplaceTheWriteBeforeIt) {
  this->initialized_();
  // on the wire
  this->write_bool_(1, true);
  this->sut_.set_enum_datapoint_value(2, 1);
  this->sut_.force_set_enum_datapoint_value(2, 0);
  ASSERT_EQ(this->queued_(), 3U);

  this->sut_.set_enum_datapoint_value(2, 2);

  EXPECT_EQ(this->queued_(), 4U);
}

// Forced writes are commands (a cover gets STOP, then OPEN): no newer write takes the place of one that waits
TEST_F(TuyaWatchdogTest, ForcedWritesAreEachSentInTheirOrder) {
  this->initialized_();
  // on the wire
  this->write_bool_(1, true);
  this->sut_.force_set_enum_datapoint_value(2, 1);
  this->sut_.force_set_enum_datapoint_value(2, 0);
  ASSERT_EQ(this->queued_(), 3U);

  this->sut_.set_enum_datapoint_value(2, 2);
  EXPECT_EQ(this->queued_(), 4U);

  for (int i = 0; i < 3; i++) {
    this->answer_(DATAPOINT_REPORT, {static_cast<uint8_t>(i == 0 ? 1 : 2), 0x04, 0x00, 0x01, 0x07});
    this->allow_send_();
    this->loop_();
  }
  const Bytes stop = frame(DATAPOINT_DELIVER, {0x02, 0x04, 0x00, 0x01, 0x01}, MODULE_VERSION);
  const Bytes open = frame(DATAPOINT_DELIVER, {0x02, 0x04, 0x00, 0x01, 0x00}, MODULE_VERSION);
  const auto stop_at = std::search(this->uart_.tx.begin(), this->uart_.tx.end(), stop.begin(), stop.end());
  const auto open_at = std::search(this->uart_.tx.begin(), this->uart_.tx.end(), open.begin(), open.end());
  ASSERT_NE(open_at, this->uart_.tx.end());
  EXPECT_LT(stop_at, open_at);
}

// A reply wait that ends with an empty queue is cleared and the next command goes out
TEST_F(TuyaWatchdogTest, ReplyWaitWithoutAQueuedCommandIsCleared) {
  this->initialized_();
  this->orphan_reply_wait_();

  this->expire_reply_();

  EXPECT_FALSE(this->waits_for_reply_());
  EXPECT_EQ(this->queued_(), 0U);

  this->uart_.tx.clear();
  this->send_heartbeat_();
  EXPECT_EQ(this->uart_.tx, frame(HEARTBEAT, {}, MODULE_VERSION));
}

TEST_F(TuyaWatchdogTest, ReplyWithoutAQueuedCommandClearsTheWait) {
  this->initialized_();
  this->orphan_reply_wait_();

  this->mcu_(HEARTBEAT, {0x01});

  EXPECT_FALSE(this->waits_for_reply_());
  EXPECT_EQ(this->queued_(), 0U);
}

// A datapoint command without a report is not sent again: on some devices every write is a key press. The
// datapoints are queried instead, the report of the query answers it
TEST_F(TuyaWatchdogTest, DatapointCommandWithoutAReportIsSentOnceThenTheDatapointsAreQueried) {
  this->initialized_();
  this->write_bool_(1, true);

  this->expire_reply_();
  this->allow_send_();
  this->loop_();

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_DELIVER, {0x01, 0x01, 0x00, 0x01, 0x01}, MODULE_VERSION)), 1U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 1U);
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  EXPECT_EQ(this->queued_(), 0U);
}

// The query after a write without a report is sent once; after three unanswered ones a write is only dropped
TEST_F(TuyaWatchdogTest, FollowUpQueryIsSentOnceAndStopsAfterThreeMisses) {
  this->initialized_();
  for (int i = 0; i < 4; i++) {
    this->write_bool_(1, true);
    // the write is dropped, the query goes out
    this->expire_reply_();
    this->allow_send_();
    this->loop_();
    // the query is dropped without a second send
    this->expire_reply_();
  }

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_DELIVER, {0x01, 0x01, 0x00, 0x01, 0x01}, MODULE_VERSION)), 4U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 3U);
  EXPECT_EQ(this->queued_(), 0U);
}

// A write without a report and without a query gives the entities the last value from the MCU again
TEST_F(TuyaWatchdogTest, WriteDroppedWithoutAQueryRepublishesTheLastReport) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  for (int i = 0; i < 3; i++) {
    this->write_bool_(1, true);
    this->expire_reply_();
    this->allow_send_();
    this->loop_();
    this->expire_reply_();
  }
  // the three unanswered queries have republished it
  App.scheduler.call(millis());
  std::vector<bool> published;
  this->sut_.register_listener(1, [&published](const TuyaDatapoint &dp) { published.push_back(dp.value_bool); });
  published.clear();

  this->write_bool_(1, true);
  this->expire_reply_();
  App.scheduler.call(millis());

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 3U);
  EXPECT_EQ(published, std::vector<bool>{false});
}

// A write without a report whose query also gets no reply gives the entities the last value from the MCU again
TEST_F(TuyaWatchdogTest, UnansweredFollowUpQueryRepublishesTheLastReport) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  std::vector<bool> published;
  this->sut_.register_listener(1, [&published](const TuyaDatapoint &dp) { published.push_back(dp.value_bool); });
  published.clear();

  this->write_bool_(1, true);
  this->expire_reply_();
  this->allow_send_();
  this->loop_();
  App.scheduler.call(millis());
  EXPECT_TRUE(published.empty());
  this->expire_reply_();
  App.scheduler.call(millis());

  EXPECT_EQ(published, std::vector<bool>{false});
}

// An MCU restart ends the wait for the query that followed a dropped write: the last report is published again
TEST_F(TuyaWatchdogTest, McuRestartRepublishesTheLastReportOfADroppedWrite) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  std::vector<bool> published;
  this->sut_.register_listener(1, [&published](const TuyaDatapoint &dp) { published.push_back(dp.value_bool); });
  published.clear();

  this->write_bool_(1, true);
  this->expire_reply_();
  this->allow_send_();
  this->loop_();
  App.scheduler.call(millis());
  EXPECT_TRUE(published.empty());
  this->mcu_(HEARTBEAT, {0x00});
  App.scheduler.call(millis());

  EXPECT_EQ(published, std::vector<bool>{false});
}

// A query answered by a report without the datapoint of the dropped write restores that datapoint too
TEST_F(TuyaWatchdogTest, FollowUpQueryAnsweredWithoutTheDatapointRepublishesTheLastReport) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  std::vector<bool> published;
  this->sut_.register_listener(1, [&published](const TuyaDatapoint &dp) { published.push_back(dp.value_bool); });
  published.clear();

  this->write_bool_(1, true);
  this->expire_reply_();
  this->allow_send_();
  this->loop_();
  this->mcu_(DATAPOINT_REPORT, {0x02, 0x01, 0x00, 0x01, 0x01});
  // not before the other frames of the reply had their time
  EXPECT_TRUE(published.empty());
  this->age_query_answer_(REPLY_TIMEOUT_MS);
  this->loop_();

  EXPECT_EQ(published, std::vector<bool>{false});
}

// An MCU that answers the query with one frame per datapoint: the written datapoint comes in a later frame
TEST_F(TuyaWatchdogTest, FollowUpQueryAnsweredInSeveralFramesKeepsTheReportedValue) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  std::vector<bool> published;
  this->sut_.register_listener(1, [&published](const TuyaDatapoint &dp) { published.push_back(dp.value_bool); });
  published.clear();

  this->write_bool_(1, true);
  this->expire_reply_();
  this->allow_send_();
  this->loop_();
  this->mcu_(DATAPOINT_REPORT, {0x02, 0x01, 0x00, 0x01, 0x01});
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});
  this->age_query_answer_(REPLY_TIMEOUT_MS);
  this->loop_();

  EXPECT_EQ(published, std::vector<bool>{true});
}

// After three misses a write without a report is followed by one query in 10 min
TEST_F(TuyaWatchdogTest, FollowUpQueryIsTriedAgainTenMinutesAfterThreeMisses) {
  this->initialized_();
  auto dropped_write = [this]() {
    this->write_bool_(1, true);
    this->expire_reply_();
    this->allow_send_();
    this->loop_();
    this->expire_reply_();
  };
  for (int i = 0; i < 4; i++)
    dropped_write();
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 3U);

  this->age_query_miss_(600000);
  dropped_write();
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 4U);
  // that miss starts the next 10 min
  dropped_write();
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 4U);
}

// An answered follow-up query ends the row of unanswered ones
TEST_F(TuyaWatchdogTest, AnsweredFollowUpQueryEndsTheRowOfMisses) {
  this->initialized_();
  // a write without a report, its query goes out
  auto dropped_write = [this]() {
    this->write_bool_(1, true);
    this->expire_reply_();
    this->allow_send_();
    this->loop_();
  };
  for (int i = 0; i < 2; i++) {
    dropped_write();
    this->expire_reply_();
  }
  dropped_write();
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x00});
  for (int i = 0; i < 3; i++) {
    dropped_write();
    this->expire_reply_();
  }

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 6U);
}

// Without the datapoint query a write without a report is dropped and nothing is queried
TEST_F(TuyaWatchdogTest, WithoutDatapointQueryAWriteWithoutAReportIsNotFollowedByAQuery) {
  this->sut_.set_datapoint_query(false);
  this->initialized_();
  this->write_bool_(1, true);

  this->expire_reply_();
  this->allow_send_();
  this->loop_();

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 0U);
  EXPECT_EQ(this->queued_(), 0U);
}

// heartbeat, datapoint_ack and datapoint_query in every combination
class TuyaOptionsTest : public TuyaWatchdogTest, public ::testing::WithParamInterface<std::tuple<bool, bool, bool>> {};

// The initialization ends, a write without a report goes out once, a report is acknowledged only with datapoint_ack
TEST_P(TuyaOptionsTest, InitializationEndsAndAWriteIsSentOnce) {
  const bool heartbeat = std::get<0>(GetParam());
  const bool ack = std::get<1>(GetParam());
  const bool query = std::get<2>(GetParam());
  this->sut_.set_heartbeat(heartbeat);
  this->sut_.set_datapoint_ack(ack);
  this->sut_.set_datapoint_query(query);

  this->run_init_(heartbeat, query);

  ASSERT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DONE);
  EXPECT_FALSE(this->init_retry_armed_());
  EXPECT_EQ(occurrences(this->uart_.tx, frame(HEARTBEAT, {}, MODULE_VERSION)), heartbeat ? 1U : 0U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(CONF_QUERY, {}, MODULE_VERSION)), heartbeat ? 1U : 0U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), query ? 1U : 0U);
  // the report that answered the query, none without the query
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_REPORT, {0x01, 0x00}, MODULE_VERSION)), ack && query ? 1U : 0U);

  this->uart_.tx.clear();
  this->write_bool_(2, true);
  this->expire_reply_();
  this->loop_();

  // dropped; with datapoint_query the query waits
  EXPECT_EQ(this->queued_(), query ? 1U : 0U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_DELIVER, {0x02, 0x01, 0x00, 0x01, 0x01}, MODULE_VERSION)), 1U);

  this->uart_.tx.clear();
  this->answer_(DATAPOINT_REPORT, {0x02, 0x01, 0x00, 0x01, 0x01});

  EXPECT_EQ(this->queued_(), 0U);

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_REPORT, {0x02, 0x00}, MODULE_VERSION)), ack ? 1U : 0U);
}

INSTANTIATE_TEST_SUITE_P(Options, TuyaOptionsTest,
                         ::testing::Combine(::testing::Bool(), ::testing::Bool(), ::testing::Bool()));

// A slow MCU gets the last value of a datapoint, the writes that wait do not pile up
TEST_F(TuyaWatchdogTest, WaitingWriteIsReplacedByANewerOneOfItsDatapoint) {
  this->initialized_();
  // on the wire
  this->write_bool_(1, true);
  this->write_bool_(1, false);
  this->write_bool_(2, true);
  ASSERT_EQ(this->queued_(), 3U);

  this->write_bool_(1, true);

  EXPECT_EQ(this->queued_(), 3U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_DELIVER, {0x01, 0x01, 0x00, 0x01, 0x01}, MODULE_VERSION)), 1U);
}

// Heartbeats are queued past the limit of the writes: a full queue still takes the newer value
TEST_F(TuyaWatchdogTest, WaitingWriteTakesTheNewerValueInAFullQueue) {
  this->initialized_();
  // the first on the wire, the queue at its limit of 32
  for (uint8_t id = 1; id <= 32; id++)
    this->write_bool_(id, true);
  this->heartbeat_timer_();
  const size_t queued = this->queued_();
  ASSERT_GT(queued, 32U);

  this->write_bool_(5, false);

  EXPECT_EQ(this->queued_(), queued);
  EXPECT_TRUE(this->waits_with_(5, 0x00));
}

// A write dropped by a full queue gives the entities the last value from the MCU again
TEST_F(TuyaWatchdogTest, WriteDroppedByAFullQueueRepublishesTheLastReport) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x28, 0x01, 0x00, 0x01, 0x00});
  std::vector<bool> published;
  this->sut_.register_listener(0x28, [&published](const TuyaDatapoint &dp) { published.push_back(dp.value_bool); });
  unsigned triggered = 0;
  this->sut_.register_update_trigger(0x28, [&triggered](const TuyaDatapoint &) { triggered++; });
  // an optimistic entity
  unsigned optimistic = 0;
  this->sut_.register_listener(0x28, true, [&optimistic](const TuyaDatapoint &) { optimistic++; });
  for (uint8_t id = 1; id <= 32; id++)
    this->write_bool_(id, true);
  published.clear();
  triggered = 0;
  optimistic = 0;

  this->write_bool_(0x28, true);
  App.scheduler.call(millis());

  EXPECT_FALSE(this->waits_with_(0x28, 0x01));
  EXPECT_EQ(published, std::vector<bool>{false});
  // no report came from the MCU: on_datapoint_update does not run and an optimistic entity keeps its value
  EXPECT_EQ(triggered, 0U);
  EXPECT_EQ(optimistic, 0U);
}

// A datapoint that ignores MCU updates keeps the value not sent
TEST_F(TuyaWatchdogTest, WriteDroppedByAFullQueueOfAnIgnoredDatapointIsNotRepublished) {
  this->initialized_();
  this->mcu_(DATAPOINT_REPORT, {0x28, 0x01, 0x00, 0x01, 0x00});
  this->sut_.add_ignore_mcu_update_on_datapoints(0x28);
  unsigned published = 0;
  this->sut_.register_listener(0x28, [&published](const TuyaDatapoint &) { published++; });
  for (uint8_t id = 1; id <= 32; id++)
    this->write_bool_(id, true);
  published = 0;

  this->write_bool_(0x28, true);
  App.scheduler.call(millis());

  EXPECT_FALSE(this->waits_with_(0x28, 0x01));
  EXPECT_EQ(published, 0U);
}

// A heartbeat reply without a status byte is answered, not a restart
TEST_F(TuyaWatchdogTest, HeartbeatReplyWithoutAStatusByteIsNotARestart) {
  this->initialized_();
  this->heartbeat_timer_();

  this->mcu_(HEARTBEAT, {});

  EXPECT_TRUE(this->working_mode_received_());
  EXPECT_TRUE(this->init_done_());
}

// The timer ticks during a long reply wait: one heartbeat waits behind the command on the wire
TEST_F(TuyaWatchdogTest, HeartbeatsDoNotPileUpBehindAReplyWait) {
  this->initialized_();
  this->write_bool_(1, true);

  for (int i = 0; i < 3; i++)
    this->heartbeat_timer_();

  EXPECT_EQ(this->queued_(), 2U);
}

// The heartbeat goes ahead of the writes that wait
TEST_F(TuyaWatchdogTest, HeartbeatIsNotHeldBackByWaitingWrites) {
  this->initialized_();
  this->write_bool_(1, true);
  this->write_bool_(2, true);
  this->heartbeat_timer_();
  this->uart_.tx.clear();

  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});
  delay(COMMAND_DELAY_MS + 5);
  this->loop_();

  EXPECT_EQ(this->uart_.tx, frame(HEARTBEAT, {}, MODULE_VERSION));
}

// A reply that waits in the UART buffer behind a report is read before the reply wait ends
TEST_F(TuyaWatchdogTest, ReplyBehindAReportInTheSameReadIsNotAMiss) {
  this->initialized_();
  this->send_heartbeat_();
  // a sync report is answered from its frame handler
  Bytes in = frame(DATAPOINT_REPORT_SYNC, {0x01, 0x01, 0x00, 0x01, 0x01});
  const Bytes reply = frame(HEARTBEAT, {0x01});
  in.insert(in.end(), reply.begin(), reply.end());
  this->uart_.rx = in;

  this->expire_reply_();

  // not sent again
  EXPECT_EQ(occurrences(this->uart_.tx, frame(HEARTBEAT, {}, MODULE_VERSION)), 1U);
  EXPECT_EQ(this->misses_(), 0U);
}

// A reply not read yet is waited for when a timer runs the queue ahead of the read of a late loop
TEST_F(TuyaWatchdogTest, ReplyInTheUartBufferIsNotAMissForATimer) {
  this->initialized_();
  this->send_heartbeat_();
  this->uart_.rx = frame(HEARTBEAT, {0x01});

  this->timer_after_reply_wait_();
  EXPECT_TRUE(this->waits_for_reply_());
  this->loop_();

  EXPECT_FALSE(this->waits_for_reply_());
  EXPECT_EQ(occurrences(this->uart_.tx, frame(HEARTBEAT, {}, MODULE_VERSION)), 1U);
  EXPECT_EQ(this->misses_(), 0U);
}

// A reply to the second send that is read after its reply wait does not count as an answer
TEST_F(TuyaWatchdogTest, ReplyToTheSecondSendReadAfterItsWaitIsAMiss) {
  this->initialized_();
  this->send_heartbeat_();
  this->expire_reply_();
  this->uart_.rx = frame(HEARTBEAT, {0x01});

  this->expire_reply_();

  EXPECT_EQ(this->misses_(), 1U);
}

// The acknowledgement goes out between two exchanges, ahead of a command that waits
TEST_F(TuyaWatchdogTest, AcknowledgementGoesAheadOfWaitingCommands) {
  this->initialized_();
  this->sut_.set_datapoint_ack(true);
  this->write_bool_(1, true);
  this->write_bool_(2, true);
  this->uart_.tx.clear();

  // answers the first write and asks for an acknowledgement
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});

  EXPECT_EQ(this->uart_.tx, frame(DATAPOINT_REPORT, {0x01, 0x00}, MODULE_VERSION));
}

TEST_F(TuyaWatchdogTest, EveryDatapointOfAReportIsAcknowledged) {
  this->initialized_();
  this->sut_.set_datapoint_ack(true);

  // a boolean of two bytes ends the parsing, the datapoint after it is acknowledged too
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x02, 0x00, 0x00, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x05});
  for (uint8_t i = 0; i < 2; i++) {
    delay(COMMAND_DELAY_MS + 5);
    this->loop_();
  }

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_REPORT, {0x01, 0x00}, MODULE_VERSION)), 1U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_REPORT, {0x02, 0x00}, MODULE_VERSION)), 1U);
}

TEST_F(TuyaWatchdogTest, DatapointCutOffByTheEndOfTheReportIsNotAcknowledged) {
  this->initialized_();
  this->sut_.set_datapoint_ack(true);

  // datapoint 2 announces four value bytes, the frame holds two
  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01, 0x02, 0x02, 0x00, 0x04, 0x00, 0x00});
  for (uint8_t i = 0; i < 2; i++) {
    delay(COMMAND_DELAY_MS + 5);
    this->loop_();
  }

  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_REPORT, {0x01, 0x00}, MODULE_VERSION)), 1U);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_REPORT, {0x02, 0x00}, MODULE_VERSION)), 0U);
}

TEST_F(TuyaWatchdogTest, ReportIsNotAcknowledgedByDefault) {
  this->initialized_();

  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});
  delay(COMMAND_DELAY_MS + 5);
  this->loop_();

  EXPECT_TRUE(this->uart_.tx.empty());
}

// A heartbeat missed at another init step is a missed heartbeat, not a failure of that step
TEST_F(TuyaWatchdogTest, HeartbeatMissedDuringTheProductStepIsCounted) {
  this->product_step_();

  this->heartbeat_without_reply_();

  EXPECT_EQ(this->misses_(), 1U);
  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_PRODUCT);
}

// At the heartbeat step the miss fails the step and is counted as well
TEST_F(TuyaWatchdogTest, HeartbeatMissedDuringTheHeartbeatStepIsCounted) {
  this->heartbeat_without_reply_();

  EXPECT_EQ(this->misses_(), 1U);
  EXPECT_TRUE(this->heartbeat_missed_());
  EXPECT_TRUE(this->init_failed_());
  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_HEARTBEAT);
}

// An MCU that stops answering at the WiFi step is rebooted at the count
TEST_F(TuyaWatchdogDeathTest, HeartbeatsMissedDuringTheWifiStepReboot) {
  this->wifi_step_();
  for (uint8_t i = 0; i + 1 < MISSED_HEARTBEATS; i++)
    this->heartbeat_without_reply_();
  EXPECT_EQ(this->misses_(), MISSED_HEARTBEATS - 1);
  EXPECT_TRUE(this->init_failed_());

  EXPECT_EXIT(this->heartbeat_without_reply_(), ::testing::ExitedWithCode(0), "");
}

// The MCU answers heartbeats but not the WiFi status: each reply sends it again, the third is the failure
TEST_F(TuyaWatchdogTest, UnansweredWifiStatusIsSentAgainOnHeartbeatReplies) {
  this->wifi_step_();
  this->status_tick_();
  for (int i = 0; i < 3; i++) {
    EXPECT_FALSE(this->init_failure_logged_());
    this->heartbeat_with_reply_();
    this->status_tick_();
  }

  EXPECT_EQ(occurrences(this->uart_.tx, {0x55, 0xAA, MODULE_VERSION, WIFI_STATE}), 4U);
  EXPECT_TRUE(this->init_failure_logged_());
  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_WIFI);
}

// An MCU without the datapoint query: the query alone is asked three times, then the first report ends the init
TEST_F(TuyaWatchdogTest, UnansweredDatapointQueryDoesNotRestartTheInitialization) {
  this->send_datapoint_query_();

  for (uint8_t round = 0; round < 3; round++) {
    // sent once more, then dropped
    this->expire_reply_();
    this->expire_reply_();
    this->uart_.tx.clear();
    this->allow_send_();
    this->mcu_(HEARTBEAT, {0x01});
    EXPECT_EQ(occurrences(this->uart_.tx, frame(PRODUCT_QUERY, {}, MODULE_VERSION)), 0U);
    EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), round < 2 ? 1U : 0U);
    EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DATAPOINT);
    // the warning status from the third miss until the first report
    EXPECT_EQ(this->sut_.status_has_warning(), round == 2);
  }

  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});
  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DONE);
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// datapoint_query: false: the reply to the WiFi status ends the initialization, the query is not written
TEST_F(TuyaWatchdogTest, WithoutDatapointQueryTheWifiStatusReplyEndsTheInitialization) {
  this->sut_.set_datapoint_query(false);
  this->wifi_step_();

  this->mcu_(WIFI_STATE, {});
  delay(COMMAND_DELAY_MS + 5);
  this->loop_();

  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DONE);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 0U);
}

// datapoint_query: false and an MCU with a status pin: the working mode reply ends the initialization
TEST_F(TuyaWatchdogTest, WithoutDatapointQueryTheWorkingModeReplyWithAStatusPinEndsTheInitialization) {
  this->sut_.set_datapoint_query(false);
  this->working_mode_step_();

  this->mcu_(CONF_QUERY, {0x0E, 0x00});
  delay(COMMAND_DELAY_MS + 5);
  this->loop_();

  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DONE);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 0U);
}

TEST_F(TuyaWatchdogTest, WifiStatusReplyStartsTheDatapointQuery) {
  this->wifi_step_();
  this->allow_send_();

  this->mcu_(WIFI_STATE, {});

  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DATAPOINT);
  EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), 1U);
}

// heartbeat: false: no heartbeat is written, the initialization starts at the product query
TEST_F(TuyaWatchdogTest, WithoutHeartbeatTheInitializationStartsAtTheProductQuery) {
  this->sut_.set_heartbeat(false);
  this->allow_send_();

  this->sut_.setup();

  EXPECT_EQ(this->uart_.tx, frame(PRODUCT_QUERY, {}, MODULE_VERSION));

  this->uart_.tx.clear();
  this->mcu_(PRODUCT_QUERY, {'p'});
  delay(COMMAND_DELAY_MS + 5);
  this->loop_();

  // no working mode query: the WiFi status is next, sent by its timer
  EXPECT_TRUE(this->uart_.tx.empty());
  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_WIFI);
}

TEST_F(TuyaWatchdogTest, WithoutHeartbeatAnUnansweredProductQueryIsSentAgain) {
  this->sut_.set_heartbeat(false);
  this->allow_send_();
  this->sut_.setup();
  // sent once more, then dropped
  this->expire_reply_();
  this->expire_reply_();
  this->uart_.tx.clear();

  // the tick of the init timer
  this->allow_send_();
  this->retry_init_();

  EXPECT_EQ(this->uart_.tx, frame(PRODUCT_QUERY, {}, MODULE_VERSION));
}

// heartbeat: false: the datapoint query is asked three times, as with a heartbeat
TEST_F(TuyaWatchdogTest, WithoutHeartbeatAnUnansweredDatapointQueryStopsAfterThreeMisses) {
  this->sut_.set_heartbeat(false);
  this->send_datapoint_query_();

  for (uint8_t round = 0; round < 3; round++) {
    // sent once more, then dropped
    this->expire_reply_();
    this->expire_reply_();
    this->uart_.tx.clear();
    // the tick of the init timer
    this->allow_send_();
    this->retry_init_();
    EXPECT_EQ(occurrences(this->uart_.tx, frame(DATAPOINT_QUERY, {}, MODULE_VERSION)), round < 2 ? 1U : 0U);
  }
  EXPECT_TRUE(this->sut_.status_has_warning());

  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});
  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DONE);
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// heartbeat: false: an MCU restart after the initialization starts the init retry again
TEST_F(TuyaWatchdogTest, WithoutHeartbeatAnMcuRestartStartsTheInitRetryAgain) {
  this->sut_.set_heartbeat(false);
  this->initialized_();
  ASSERT_FALSE(this->init_retry_armed_());

  this->allow_send_();
  this->mcu_(HEARTBEAT, {0x00});

  EXPECT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_PRODUCT);
  EXPECT_TRUE(this->init_retry_armed_());
}

TEST_F(TuyaWatchdogDeathTest, SilentMcuRebootsTheModuleAtTheCount) {
  this->initialized_();

  EXPECT_EXIT(
      {
        for (uint8_t i = 0; i < MISSED_HEARTBEATS; i++)
          this->heartbeat_without_reply_();
      },
      ::testing::ExitedWithCode(0), "");
}

// Seen on a BHT-002: replies 1 to 4 s late in turn, so every other one is in time
TEST_F(TuyaWatchdogDeathTest, McuThatAnswersInTimeOnlyNowAndThenRebootsTheModule) {
  this->initialized_();
  this->heartbeat_without_reply_();
  this->heartbeat_with_reply_();
  this->heartbeat_with_late_reply_();
  ASSERT_EQ(this->misses_(), 1U);

  EXPECT_EXIT(this->heartbeat_without_reply_(), ::testing::ExitedWithCode(0), "");
}

}  // namespace esphome::tuya::testing
