#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/tuya/tuya_uart.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "common.h"

namespace esphome::tuya::testing {

namespace {

constexpr uint8_t HEARTBEAT = 0x00;
constexpr uint8_t PRODUCT_QUERY = 0x01;
constexpr uint8_t CONF_QUERY = 0x02;
constexpr uint8_t DATAPOINT_REPORT = 0x07;
constexpr uint8_t DATAPOINT_QUERY = 0x08;
constexpr uint8_t WIFI_RSSI = 0x24;
constexpr uint8_t WEATHER_ENABLE = 0x20;
constexpr uint8_t WEATHER_DATA = 0x21;
constexpr uint8_t EXTENDED_SERVICES = 0x34;
constexpr uint8_t REQUEST_WEATHER = 0x03;
constexpr uint8_t RESET_NOTIFICATION = 0x04;
// just past the 5 s in which a request counts as answered by the last frame
constexpr uint32_t PAST_DEBOUNCE_MS = 5100;
// just past the 1 s the component waits for a reply
constexpr int PAST_RECEIVE_TIMEOUT_MS = 1100;
constexpr int MAX_RETRIES = 10;
constexpr uint32_t UPDATE_INTERVAL_MS = 2000;
constexpr uint32_t PAST_HALF_UPDATE_INTERVAL_MS = 1100;

using Bytes = std::vector<uint8_t>;

TuyaWeatherValue int_value(const char *key, int32_t value) { return TuyaWeatherValue{key, false, value, {}}; }
TuyaWeatherValue string_value(const char *key, std::string value) {
  return TuyaWeatherValue{key, true, 0, std::move(value)};
}

// One entry of a 0x21 payload: key length, key, type, value length, value
void put_entry(Bytes &payload, const char *key, uint8_t type, const Bytes &value) {
  payload.push_back(static_cast<uint8_t>(strlen(key)));
  payload.insert(payload.end(), key, key + strlen(key));
  payload.push_back(type);
  payload.push_back(static_cast<uint8_t>(value.size()));
  payload.insert(payload.end(), value.begin(), value.end());
}

}  // namespace

// Friend of TuyaUART: the timer callbacks are called directly, the host scheduler runs on the real clock.
// The weather rules read the loop clock, which the fixture sets; the reply timeout runs on the real clock.
class TuyaWeatherTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->now_ = millis() | 1;
    this->sut_.set_uart_parent(&this->uart_);
    this->mcu_(HEARTBEAT, {0x01});
    this->sent_(PRODUCT_QUERY);
    this->finish_init_();
  }

  // The timers capture &sut_; drop them before the fixture dies
  void TearDown() override {
    App.scheduler.cancel_timeout(&this->sut_, HEARTBEAT_TIMEOUT_ID);
    App.scheduler.cancel_interval(&this->sut_, INIT_RETRY_INTERVAL_ID);
    App.scheduler.cancel_interval(&this->sut_, WIFI_STATUS_INTERVAL_ID);
    App.scheduler.cancel_timeout(&this->sut_, DATAPOINT_DUMP_TIMEOUT_ID);
    App.scheduler.cancel_interval(&this->sut_, FORCE_TIME_SYNC_INTERVAL_ID);
    App.scheduler.cancel_interval(&this->sut_, WEATHER_INTERVAL_ID);
    App.scheduler.cancel_interval(&this->sut_, WEATHER_RETRY_INTERVAL_ID);
    App.scheduler.call(millis());
    App.scheduler.trim_freelist();
  }

  // Product, working mode with a status pin, first datapoint report
  void finish_init_() {
    this->mcu_(PRODUCT_QUERY, {'p'});
    this->sent_(CONF_QUERY);
    this->mcu_(CONF_QUERY, {0x0E, 0x00});
    this->sent_(DATAPOINT_QUERY);
    this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});
    ASSERT_EQ(this->sut_.get_init_state(), TuyaInitState::INIT_DONE);
  }

  // 0x34/0x03 from the MCU, returns the result byte
  uint8_t request_() {
    this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
    Bytes result = this->sent_(EXTENDED_SERVICES);
    if (result.size() != 2 || result[0] != REQUEST_WEATHER) {
      ADD_FAILURE() << "no result of the weather request";
      return 0xFF;
    }
    return result[1];
  }

  // A frame from the MCU
  void mcu_(uint8_t cmd, const Bytes &payload) {
    Bytes frame{0x55, 0xAA, 0x03, cmd, static_cast<uint8_t>(payload.size() >> 8), static_cast<uint8_t>(payload.size())};
    frame.insert(frame.end(), payload.begin(), payload.end());
    uint8_t checksum = 0;
    for (uint8_t b : frame)
      checksum += b;
    frame.push_back(checksum);
    this->uart_.rx.insert(this->uart_.rx.end(), frame.begin(), frame.end());
    this->loop_();
  }

  // One loop of the component at the fixture's loop clock
  void loop_() {
    LoopBlockingGuard{nullptr, nullptr, this->now_};
    this->sut_.loop();
  }

  // Moves the loop clock
  void advance_(uint32_t ms) { this->now_ += ms; }

  // Runs the component until it has written a frame, returns the raw frame
  Bytes sent_raw_() {
    for (int i = 0; i < 500; i++) {
      this->loop_();
      Bytes &tx = this->uart_.tx;
      if (tx.size() >= 7) {
        size_t size = 7 + ((tx[4] << 8) | tx[5]);
        if (tx.size() >= size) {
          Bytes frame(tx.begin(), tx.begin() + size);
          tx.erase(tx.begin(), tx.begin() + size);
          return frame;
        }
      }
      delay(1);
    }
    ADD_FAILURE() << "no frame written";
    return {};
  }

  // Same, checks header, command and checksum and returns the payload
  Bytes sent_(uint8_t cmd) {
    Bytes frame = this->sent_raw_();
    if (frame.empty())
      return {};
    uint8_t checksum = 0;
    for (size_t i = 0; i + 1 < frame.size(); i++)
      checksum += frame[i];
    EXPECT_EQ(frame[0], 0x55);
    EXPECT_EQ(frame[1], 0xAA);
    EXPECT_EQ(frame[2], 0x00);
    EXPECT_EQ(frame[3], cmd);
    EXPECT_EQ(frame.back(), checksum);
    return Bytes(frame.begin() + 6, frame.end() - 1);
  }

  // The MCU enables the service with a key list; nothing is configured, so no 0x21 follows
  void enable_(const std::vector<const char *> &keys) {
    Bytes payload;
    for (const char *key : keys) {
      payload.push_back(static_cast<uint8_t>(strlen(key)));
      payload.insert(payload.end(), key, key + strlen(key));
    }
    this->mcu_(WEATHER_ENABLE, payload);
    EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x01, 0x00}));
  }

  // Payload of the next 0x21 frame; the MCU acknowledges it
  Bytes weather_frame_() {
    Bytes payload = this->sent_(WEATHER_DATA);
    this->mcu_(WEATHER_DATA, {});
    return payload;
  }

  void expect_nothing_sent_() {
    this->pump_(20);
    EXPECT_TRUE(this->uart_.tx.empty());
  }

  // Runs the component for a time on the real clock
  void pump_(uint32_t ms) {
    for (const uint32_t start = millis(); millis() - start < ms; delay(1))
      this->loop_();
  }

  // One tick of the retry timer
  void retry_() {
    LoopBlockingGuard{nullptr, nullptr, this->now_};
    this->sut_.retry_weather_();
  }

  // One tick of the update_interval timer
  void update_() {
    LoopBlockingGuard{nullptr, nullptr, this->now_};
    this->sut_.update_weather_();
  }

  // True when the retry timer was still set; it is cancelled either way
  bool stop_retry_() { return App.scheduler.cancel_interval(&this->sut_, WEATHER_RETRY_INTERVAL_ID); }

  // The friendship does not reach the test bodies
  void before_init_done_() { this->sut_.init_state_ = TuyaInitState::INIT_DATAPOINT; }
  bool update_empty_() const { return this->sut_.weather_update_empty_; }
  uint8_t unrequested_() const { return this->sut_.weather_unrequested_; }
  bool empty_warned_() const { return this->sut_.weather_empty_warned_ != 0; }
  uint32_t empty_sources_() const { return this->sut_.weather_empty_warned_; }
  uint32_t tx_end_() const { return this->sut_.weather_tx_end_; }

  // The frame that waits for its ack gets none and is dropped
  void lose_frame_() {
    this->pump_(PAST_RECEIVE_TIMEOUT_MS);
    EXPECT_TRUE(this->uart_.tx.empty());
  }

  uint32_t now_{1};
  MockUARTComponent uart_;
  TuyaUART sut_;
};

// The update timer has its own scheduler id: ending the initialization must not cancel it
TEST_F(TuyaWeatherTest, UpdateTimerDoesNotShareAnIdWithTheInitRetry) {
  static_assert(WEATHER_INTERVAL_ID != INIT_RETRY_INTERVAL_ID && WEATHER_RETRY_INTERVAL_ID != INIT_RETRY_INTERVAL_ID);
  static_assert(WEATHER_INTERVAL_ID > FORCE_TIME_SYNC_INTERVAL_ID && WEATHER_RETRY_INTERVAL_ID > WEATHER_INTERVAL_ID);
  this->sut_.set_weather_update_interval(UPDATE_INTERVAL_MS);
  this->enable_({"w.temp"});
  EXPECT_FALSE(App.scheduler.cancel_interval(&this->sut_, INIT_RETRY_INTERVAL_ID));
  EXPECT_TRUE(App.scheduler.cancel_interval(&this->sut_, WEATHER_INTERVAL_ID));
}

TEST_F(TuyaWeatherTest, IntegerIsBigEndianInt32) {
  this->enable_({"w.temp"});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", -2)}));
  const Bytes expected{0x55, 0xAA, 0x00, 0x21, 0x00, 0x0E, 0x01, 0x06, 'w',  '.', 't',
                       'e',  'm',  'p',  0x00, 0x04, 0xFF, 0xFF, 0xFF, 0xFE, 0x8F};
  EXPECT_EQ(this->sent_raw_(), expected);
}

TEST_F(TuyaWeatherTest, KeyNotRequestedIsSkipped) {
  this->enable_({"w.temp"});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.humidity", 50), int_value("w.temp", 21)}));
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, EmptyKeyListTakesEveryKey) {
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.humidity", 50), string_value("w.windDir", "NE")}));
  Bytes expected{0x01};
  put_entry(expected, "w.humidity", 0x00, {0x00, 0x00, 0x00, 0x32});
  put_entry(expected, "w.windDir", 0x01, {'N', 'E'});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, ForecastRequestSendsTodayAsDayZero) {
  this->enable_({"w.temp", "w.conditionNum", "w.date.3"});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21), string_value("w.conditionNum", "120")}));
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x15});
  put_entry(expected, "w.conditionNum.0", 0x01, {'1', '2', '0'});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// Tuya's MCU SDK cuts the day off every key of a forecast answer, the c. keys included
TEST_F(TuyaWeatherTest, ForecastRequestSendsCityKeysAsDayZero) {
  this->enable_({"w.temp", "c.city", "w.date.3"});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21), string_value("c.city", "Vilnius")}));
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x15});
  put_entry(expected, "c.city.0", 0x01, {'V', 'i', 'l', 'n', 'i', 'u', 's'});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, DayZeroKeyReplacesPlainKey) {
  this->enable_({"w.temp", "w.date.3"});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 5), int_value("w.temp.0", 7)}));
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x07});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, ForecastDayBound) {
  this->enable_({"w.temp", "w.date.2"});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp.1", 3), int_value("w.temp.2", 4)}));
  Bytes expected{0x01};
  put_entry(expected, "w.temp.1", 0x00, {0x00, 0x00, 0x00, 0x03});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, ForecastKeyWithoutForecastRequestIsNotSent) {
  this->enable_({"w.temp"});
  EXPECT_FALSE(this->sut_.send_weather({int_value("w.temp.1", 3)}));
  this->expect_nothing_sent_();
}

TEST_F(TuyaWeatherTest, StringLimitIs99Bytes) {
  this->enable_({"w.conditionNum", "w.windDir"});
  // the value that fits is sent, the call reports the one left out
  EXPECT_FALSE(this->sut_.send_weather(
      {string_value("w.conditionNum", std::string(100, 'a')), string_value("w.windDir", std::string(99, 'b'))}));
  Bytes expected{0x01};
  put_entry(expected, "w.windDir", 0x01, Bytes(99, 'b'));
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A value too long for the frame is reported by the call inside a request too
TEST_F(TuyaWeatherTest, TooLongStringInARequestIsReported) {
  bool long_sent = true, short_sent = false;
  this->sut_.add_on_weather_request_callback([&](const std::vector<std::string> &) {
    long_sent = this->sut_.send_weather({string_value("w.conditionNum", std::string(100, 'a'))});
    short_sent = this->sut_.send_weather({int_value("w.temp", 21)});
  });
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_FALSE(long_sent);
  EXPECT_TRUE(short_sent);
}

// A value too long is not kept: the value given after it for its key is sent
TEST_F(TuyaWeatherTest, ValueAfterATooLongOneOfItsKeyIsSent) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    EXPECT_FALSE(this->sut_.send_weather({string_value("w.conditionNum", std::string(100, 'a'))}));
    EXPECT_TRUE(this->sut_.send_weather({string_value("w.conditionNum", "120")}));
  });
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.conditionNum", 0x01, {'1', '2', '0'});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A key the MCU did not ask for is skipped before its value is looked at
TEST_F(TuyaWeatherTest, TooLongValueOfAKeyNotAskedForIsNotReported) {
  bool sent = false;
  this->sut_.add_on_weather_request_callback([&](const std::vector<std::string> &) {
    sent = this->sut_.send_weather({string_value("w.tips", std::string(100, 'a')), int_value("w.temp", 21)});
  });
  this->enable_({"w.temp"});
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  EXPECT_TRUE(sent);
}

// In a request an action with no value of a key the MCU asked for reports that nothing of it is sent
TEST_F(TuyaWeatherTest, NoRequestedKeyInARequestIsReported) {
  bool other = true, asked = false;
  this->sut_.add_on_weather_request_callback([&](const std::vector<std::string> &) {
    other = this->sut_.send_weather({int_value("w.humidity", 50)});
    asked = this->sut_.send_weather({int_value("w.temp", 21)});
  });
  this->enable_({"w.temp"});
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  EXPECT_FALSE(other);
  EXPECT_TRUE(asked);
}

// The MCU asks for w.sunRise or for w.sunrise: the key goes out as it spelled it, a forecast day too
TEST_F(TuyaWeatherTest, KeyIsSentInTheSpellingOfTheMcu) {
  this->enable_({"w.sunRise", "w.date.2"});
  EXPECT_TRUE(this->sut_.send_weather({string_value("w.sunrise", "06:10"), string_value("w.sunrise.1", "06:12")}));
  Bytes expected{0x01};
  put_entry(expected, "w.sunRise.0", 0x01, {'0', '6', ':', '1', '0'});
  put_entry(expected, "w.sunRise.1", 0x01, {'0', '6', ':', '1', '2'});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, NotSentBeforeTheMcuEnablesTheService) {
  EXPECT_FALSE(this->sut_.send_weather({int_value("w.temp", 21)}));
  this->expect_nothing_sent_();
}

// 0x34/0x03: the result byte goes out first, then the values the request callback collected
TEST_F(TuyaWeatherTest, OnDemandRequestIsAcknowledgedBeforeTheFrame) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &keys) {
    EXPECT_TRUE(keys.empty());
    EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21)}));
  });
  this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
  EXPECT_EQ(this->sent_(EXTENDED_SERVICES), (Bytes{REQUEST_WEATHER, 0x00}));
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, OnDemandRequestWithoutValuesGetsFailureResult) {
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

TEST_F(TuyaWeatherTest, IncompleteAnswerDoesNotStartTheRequestLimit) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather({string_value("w.conditionNum", std::string(100, 'a')), int_value("w.temp", 21)});
  });
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, IncompleteAnswerDoesNotCoverARequestRightAfterIt) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather({string_value("w.conditionNum", std::string(100, 'a')), int_value("w.temp", 21)});
  });
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A request served by an incomplete answer stays pending: the answer is built again on the retry timer, ten times
TEST_F(TuyaWeatherTest, IncompleteAnswerToARequestIsTriedAgainTenTimes) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather({string_value("w.conditionNum", std::string(100, 'a')), int_value("w.temp", 21)});
  });
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
  for (int i = 0; i < MAX_RETRIES; i++) {
    // the timer runs first after a short offset: that tick does nothing
    this->retry_();
    this->retry_();
    EXPECT_EQ(this->weather_frame_(), expected);
  }
  // the timer is not started again after the tenth frame
  EXPECT_FALSE(this->stop_retry_());
  this->expect_nothing_sent_();
}

TEST_F(TuyaWeatherTest, SecondRequestIsRefusedUntilTheMcuRestarts) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
  // heartbeat 0x00: the MCU restarted
  this->mcu_(HEARTBEAT, {0x00});
  this->sent_(PRODUCT_QUERY);
  this->finish_init_();
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, QueuedFramesAreDroppedWhenTheMcuRestarts) {
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21)}));
  // one frame of values waits at most
  EXPECT_FALSE(this->sut_.send_weather({int_value("w.humidity", 50)}));
  this->mcu_(HEARTBEAT, {0x00});
  Bytes frame = this->sent_raw_();
  // the frame may have left before the restart
  if (frame.size() > 3 && frame[3] == WEATHER_DATA)
    frame = this->sent_raw_();
  ASSERT_GT(frame.size(), 3u);
  EXPECT_EQ(frame[3], PRODUCT_QUERY);
  this->finish_init_();
  this->expect_nothing_sent_();
}

// 0x20 that finds no value: the request callback runs again on every retry tick, ten times in all
TEST_F(TuyaWeatherTest, EnableWithoutValuesIsRetriedTenTimes) {
  int calls = 0;
  this->sut_.add_on_weather_request_callback([&calls](const std::vector<std::string> &) { calls++; });
  this->enable_({"w.temp"});
  // the timer runs first after a short offset: that tick does nothing
  this->retry_();
  EXPECT_EQ(calls, 1);
  for (int i = 0; i < MAX_RETRIES - 1; i++)
    this->retry_();
  EXPECT_EQ(calls, MAX_RETRIES);
  EXPECT_TRUE(this->stop_retry_());
  this->sut_.add_on_weather_request_callback([](const std::vector<std::string> &) {});
  this->enable_({"w.temp"});
  this->retry_();
  for (int i = 0; i < MAX_RETRIES; i++)
    this->retry_();
  EXPECT_FALSE(this->stop_retry_());
  this->expect_nothing_sent_();
}

TEST_F(TuyaWeatherTest, RetryEndsWithTheFirstFrame) {
  bool ready = false;
  this->sut_.add_on_weather_request_callback([this, &ready](const std::vector<std::string> &) {
    if (ready)
      this->sut_.send_weather({int_value("w.temp", 21)});
  });
  this->enable_({"w.temp"});
  this->retry_();
  this->retry_();
  this->expect_nothing_sent_();
  ready = true;
  this->retry_();
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  EXPECT_FALSE(this->stop_retry_());
}

// Values of one key do not answer the request for the others
TEST_F(TuyaWeatherTest, SendOutsideARequestKeepsTheRetry) {
  this->sut_.add_on_weather_request_callback([](const std::vector<std::string> &) {});
  this->enable_({"w.temp", "w.humidity"});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21)}));
  EXPECT_TRUE(this->stop_retry_());
}

// update_interval: no frame when the MCU acknowledged an answer less than half an interval ago
TEST_F(TuyaWeatherTest, UpdateIsSkippedAfterARecentAnswer) {
  this->sut_.set_weather_update_interval(UPDATE_INTERVAL_MS);
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->enable_({"w.temp"});
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  // the first tick comes after a short offset and does nothing, the second one finds the recent answer
  this->update_();
  this->update_();
  this->expect_nothing_sent_();
  this->advance_(PAST_HALF_UPDATE_INTERVAL_MS);
  this->update_();
  EXPECT_EQ(this->weather_frame_(), expected);
}

// An ack that arrives after the frame was given up does not count as an answer
TEST_F(TuyaWeatherTest, LateAckIsIgnored) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->sent_(WEATHER_DATA), expected);
  this->lose_frame_();
  this->mcu_(WEATHER_DATA, {});
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A frame of a send_weather() call outside a request is not the answer to a request
TEST_F(TuyaWeatherTest, FrameOutsideARequestDoesNotAnswerARequest) {
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.humidity", 50)}));
  this->sent_(WEATHER_DATA);
  // the result goes out when the wait for the frame's ack has ended
  this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
  this->pump_(PAST_RECEIVE_TIMEOUT_MS);
  EXPECT_EQ(this->sent_(EXTENDED_SERVICES), (Bytes{REQUEST_WEATHER, 0x01}));
}

// A UART that takes two bytes per loop pass: the frame is written in parts over many loop passes, and a command
// queued in between goes out after it
TEST_F(TuyaWeatherTest, LongFrameIsWrittenInPartsAndNotGivenUp) {
  this->uart_.room = 2;
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather(
        {string_value("w.conditionNum", std::string(99, 'a')), string_value("w.condition", std::string(99, 'b')),
         string_value("w.tips", std::string(99, 'c')), string_value("w.windDir", std::string(99, 'd')),
         string_value("w.sunrise", std::string(99, 'e')), string_value("w.sunset", std::string(99, 'f'))});
  });
  EXPECT_EQ(this->request_(), 0x00);
  // while the frame is written the MCU asks for the signal strength and sends an ack that cannot be for it
  this->mcu_(WIFI_RSSI, {});
  this->mcu_(WEATHER_DATA, {});
  // header, command and checksum of the frame are checked: nothing was written into it
  EXPECT_GT(this->weather_frame_().size(), 600u);
  EXPECT_EQ(this->sent_(WIFI_RSSI).size(), 1u);
  EXPECT_EQ(this->request_(), 0x00);
  this->expect_nothing_sent_();
}

// A frame handed to the UART at once is still on the wire for 0.7 s at 9600 baud: the reply wait starts after that
TEST_F(TuyaWeatherTest, ReplyWaitStartsWhenTheFrameHasLeftTheUart) {
  this->uart_.set_baud_rate(9600);
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather(
        {string_value("w.conditionNum", std::string(99, 'a')), string_value("w.condition", std::string(99, 'b')),
         string_value("w.tips", std::string(99, 'c')), string_value("w.windDir", std::string(99, 'd')),
         string_value("w.sunrise", std::string(99, 'e')), string_value("w.sunset", std::string(99, 'f'))});
  });
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_GT(this->sent_(WEATHER_DATA).size(), 600u);
  // past a reply wait that started at the hand-over, within the one that starts when the frame has left
  this->pump_(PAST_RECEIVE_TIMEOUT_MS + 200);
  // the ack counts: the next request is served by this frame
  this->mcu_(WEATHER_DATA, {});
  EXPECT_EQ(this->request_(), 0x00);
  this->expect_nothing_sent_();
}

// The whole frame is with the UART, by the baud estimate it is still on the wire: the ack counts
TEST_F(TuyaWeatherTest, AckBeforeTheEndByTheBaudEstimateCounts) {
  this->uart_.set_baud_rate(9600);
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather(
        {string_value("w.conditionNum", std::string(99, 'a')), string_value("w.condition", std::string(99, 'b')),
         string_value("w.tips", std::string(99, 'c')), string_value("w.windDir", std::string(99, 'd')),
         string_value("w.sunrise", std::string(99, 'e')), string_value("w.sunset", std::string(99, 'f'))});
  });
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_GT(this->weather_frame_().size(), 600u);
  EXPECT_EQ(this->request_(), 0x00);
  this->expect_nothing_sent_();
}

// A value that does not fit into the frame of an answer any more is refused when it is given
TEST_F(TuyaWeatherTest, ValueOverTheFrameSizeIsRefusedInARequest) {
  bool first = false, second = true;
  this->sut_.add_on_weather_request_callback([this, &first, &second](const std::vector<std::string> &) {
    first = this->sut_.send_weather(
        {string_value("w.conditionNum", std::string(99, 'a')), string_value("w.condition", std::string(99, 'b')),
         string_value("w.tips", std::string(99, 'c')), string_value("w.windDir", std::string(99, 'd')),
         string_value("w.sunrise", std::string(99, 'e')), string_value("w.sunset", std::string(99, 'f')),
         string_value("w.pm25", std::string(99, 'g')), string_value("w.aqi", std::string(99, 'h')),
         string_value("w.realFeel", std::string(99, 'i'))});
    second = this->sut_.send_weather({string_value("w.humidity", std::string(99, 'j'))});
  });
  this->request_();
  EXPECT_LE(this->weather_frame_().size(), 1024u);
  EXPECT_TRUE(first);
  EXPECT_FALSE(second);
}

// The UART takes the payload after a pause: its time on the wire starts at that write, not at the header
TEST_F(TuyaWeatherTest, PauseWhileAFrameIsWrittenMovesItsEndOnTheWire) {
  this->uart_.set_baud_rate(9600);
  this->uart_.room = 0;
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  EXPECT_EQ(this->request_(), 0x00);
  this->pump_(150);
  this->uart_.room = 4096;
  const uint32_t written = millis();
  this->loop_();
  EXPECT_GT(static_cast<int32_t>(this->tx_end_() - written), 0);
}

// The MCU restarts while a frame is written: the frame is written to its end once and not waited for
TEST_F(TuyaWeatherTest, FrameOnTheWireIsFinishedOnceWhenTheMcuRestarts) {
  this->uart_.room = 2;
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  EXPECT_EQ(this->request_(), 0x00);
  for (int i = 0; i < 500 && this->uart_.tx.size() < 6; i++)
    this->pump_(1);
  ASSERT_EQ(this->uart_.tx.size(), 6u);  // the header, no payload byte yet
  this->mcu_(HEARTBEAT, {0x00});
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->sent_(WEATHER_DATA), expected);
  this->sent_(PRODUCT_QUERY);
  this->finish_init_();
  this->expect_nothing_sent_();
}

// A second enable request while an answer waits for its ack queues no second answer; the next try sends one
TEST_F(TuyaWeatherTest, EnableWhileAnAnswerWaitsQueuesNoSecondAnswer) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->enable_({"w.temp"});
  this->sent_(WEATHER_DATA);
  this->mcu_(WEATHER_ENABLE, {0x06, 'w', '.', 't', 'e', 'm', 'p'});
  this->mcu_(WEATHER_DATA, {});
  EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x01, 0x00}));
  this->expect_nothing_sent_();
  EXPECT_TRUE(this->stop_retry_());
}

// An answer that waits when the MCU sends a new key list is not the answer to a request after that list
TEST_F(TuyaWeatherTest, AnswerOfAnEarlierKeyListDoesNotStartTheRequestLimit) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->enable_({"w.temp"});
  this->sent_(WEATHER_DATA);
  this->mcu_(WEATHER_ENABLE, {0x06, 'w', '.', 't', 'e', 'm', 'p', 0x06, 'w', '.', 'p', 'm', '2', '5'});
  this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
  this->mcu_(WEATHER_DATA, {});
  EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x01, 0x00}));
  EXPECT_EQ(this->sent_(EXTENDED_SERVICES), (Bytes{REQUEST_WEATHER, 0x00}));
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// The request after a new key list is served by the retry: the ack of that frame starts the 20 min limit
TEST_F(TuyaWeatherTest, RetryAfterANewKeyListServesTheRequest) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->enable_({"w.temp"});
  this->sent_(WEATHER_DATA);
  this->mcu_(WEATHER_ENABLE, {0x06, 'w', '.', 't', 'e', 'm', 'p', 0x06, 'w', '.', 'p', 'm', '2', '5'});
  this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
  this->mcu_(WEATHER_DATA, {});
  EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x01, 0x00}));
  EXPECT_EQ(this->sent_(EXTENDED_SERVICES), (Bytes{REQUEST_WEATHER, 0x00}));
  this->retry_();
  this->retry_();
  this->weather_frame_();
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// A value given for the key of a refused one makes the answer complete: the 20 min limit starts
TEST_F(TuyaWeatherTest, ReplacedTooLongValueLeavesTheAnswerComplete) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather({string_value("w.conditionNum", std::string(100, 'a'))});
    this->sut_.send_weather({string_value("w.conditionNum", "120")});
  });
  EXPECT_EQ(this->request_(), 0x00);
  this->weather_frame_();
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// Outside a forecast no ".0" is counted: ten values that fill the frame to 1010 bytes are all taken
TEST_F(TuyaWeatherTest, FrameSizeIsCountedWithoutTheDayOutsideAForecast) {
  bool sent = false;
  this->sut_.add_on_weather_request_callback([this, &sent](const std::vector<std::string> &) {
    sent = this->sut_.send_weather(
        {string_value("w.conditionNum", std::string(99, 'a')), string_value("w.condition", std::string(99, 'b')),
         string_value("w.tips", std::string(99, 'c')), string_value("w.windDir", std::string(99, 'd')),
         string_value("w.sunrise", std::string(99, 'e')), string_value("w.sunset", std::string(99, 'f')),
         string_value("w.pm25", std::string(99, 'g')), string_value("w.aqi", std::string(99, 'h')),
         string_value("w.realFeel", std::string(99, 'i')), int_value("w.temp", 21)});
  });
  this->enable_({"w.conditionNum", "w.condition", "w.tips", "w.windDir", "w.sunrise", "w.sunset", "w.pm25", "w.aqi",
                 "w.realFeel", "w.temp"});
  EXPECT_EQ(this->weather_frame_().size(), 1010u);
  EXPECT_TRUE(sent);
}

// 0x20 without a key list: configured forecast keys make it a forecast
TEST_F(TuyaWeatherTest, EnableWithoutKeysSendsConfiguredForecastWithDays) {
  sensor::Sensor today, tomorrow;
  this->sut_.init_weather_sources(2, 0, 2);
  this->sut_.add_weather_source("w.temp", &today);
  this->sut_.add_weather_source("w.temp.1", &tomorrow);
  today.publish_state(21.0f);
  tomorrow.publish_state(19.0f);
  this->enable_({});
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x15});
  put_entry(expected, "w.temp.1", 0x00, {0x00, 0x00, 0x00, 0x13});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// The same for the values of a tuya.send_weather outside a request
TEST_F(TuyaWeatherTest, SendWithoutKeysSendsAForecastWithDays) {
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21), int_value("w.temp.1", 19)}));
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x15});
  put_entry(expected, "w.temp.1", 0x00, {0x00, 0x00, 0x00, 0x13});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A frame that gets no ack keeps serving the request: the ack of the frame built again starts the 20 min limit
TEST_F(TuyaWeatherTest, AnswerBuiltAgainStartsTheRequestLimit) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->sent_(WEATHER_DATA), expected);
  this->lose_frame_();
  this->retry_();
  this->retry_();
  EXPECT_EQ(this->weather_frame_(), expected);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// A request that the answer of the enable request serves starts the 20 min limit with the ack of that answer
TEST_F(TuyaWeatherTest, RequestServedByTheEnableAnswerStartsTheRequestLimit) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->enable_({"w.temp"});
  this->sent_(WEATHER_DATA);
  // the request comes while the frame waits for its ack, the result byte goes out after the ack
  this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
  this->mcu_(WEATHER_DATA, {});
  EXPECT_EQ(this->sent_(EXTENDED_SERVICES), (Bytes{REQUEST_WEATHER, 0x00}));
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// The same when the answer was acknowledged before the request came
TEST_F(TuyaWeatherTest, RequestRightAfterTheAckOfTheEnableAnswerStartsTheRequestLimit) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->enable_({"w.temp"});
  this->weather_frame_();
  EXPECT_EQ(this->request_(), 0x00);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// In a forecast a source for w.temp.0 gives today's value: the plain source without a state leaves the answer complete
TEST_F(TuyaWeatherTest, DayZeroSourceStandsInForThePlainSourceWithoutAState) {
  sensor::Sensor plain, today;
  this->sut_.init_weather_sources(2, 0);
  this->sut_.add_weather_source("w.temp", &plain);
  this->sut_.add_weather_source("w.temp.0", &today);
  today.publish_state(21.0f);
  this->enable_({"w.temp", "w.date.3"});
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  // complete: the request it serves starts the 20 min limit
  EXPECT_EQ(this->request_(), 0x00);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// The report that ends the initialization is published before the answer to an earlier enable request is collected
TEST_F(TuyaWeatherTest, DatapointsOfTheLastInitReportArePublishedBeforeTheAnswer) {
  bool published = false;
  bool published_at_request = false;
  this->sut_.register_listener(1, [flag = &published](const TuyaDatapoint &) { *flag = true; });
  this->sut_.add_on_weather_request_callback(
      [&published, &published_at_request](const std::vector<std::string> &) { published_at_request = published; });
  // heartbeat 0x00: the MCU restarted
  this->mcu_(HEARTBEAT, {0x00});
  this->sent_(PRODUCT_QUERY);
  this->mcu_(PRODUCT_QUERY, {'p'});
  this->sent_(CONF_QUERY);
  this->mcu_(CONF_QUERY, {0x0E, 0x00});
  this->sent_(DATAPOINT_QUERY);
  this->mcu_(WEATHER_ENABLE, {0x06, 'w', '.', 't', 'e', 'm', 'p'});
  published = false;

  this->mcu_(DATAPOINT_REPORT, {0x01, 0x01, 0x00, 0x01, 0x01});

  EXPECT_TRUE(published_at_request);
}

// An MCU that stops acknowledging: one frame of values waits, the next call is refused
TEST_F(TuyaWeatherTest, SecondFrameOfValuesIsRefusedWhileTheFirstWaits) {
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21)}));
  EXPECT_FALSE(this->sut_.send_weather({int_value("w.temp", 22)}));
  this->weather_frame_();
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 22)}));
}

TEST_F(TuyaWeatherTest, EnableWithAnEmptyKeyIsRefused) {
  this->mcu_(WEATHER_ENABLE, {0x00});
  EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x00, 0x01}));
  EXPECT_FALSE(this->sut_.send_weather({int_value("w.temp", 21)}));
  this->expect_nothing_sent_();
}

TEST_F(TuyaWeatherTest, EnableWithTooManyKeysIsRefused) {
  Bytes payload;
  for (int i = 0; i < 65; i++) {
    payload.push_back(0x01);
    payload.push_back('k');
  }
  this->mcu_(WEATHER_ENABLE, payload);
  EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x00, 0x01}));
  EXPECT_FALSE(this->sut_.send_weather({int_value("k", 21)}));
  this->expect_nothing_sent_();
}

// 30 keys make a 337 byte frame, above the 255 bytes of a build without the weather service
TEST_F(TuyaWeatherTest, EnableLongerThan255BytesIsAccepted) {
  this->enable_(std::vector<const char *>(30, "w.pressure"));
}

// 0x34/0x03 after a restart of the module alone: no key list, configured forecast keys make it a forecast
TEST_F(TuyaWeatherTest, RequestWithoutEnableSendsConfiguredForecastWithDays) {
  sensor::Sensor today, tomorrow;
  this->sut_.init_weather_sources(2, 0, 2);
  this->sut_.add_weather_source("w.temp", &today);
  this->sut_.add_weather_source("w.temp.1", &tomorrow);
  today.publish_state(21.0f);
  tomorrow.publish_state(19.0f);
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x15});
  put_entry(expected, "w.temp.1", 0x00, {0x00, 0x00, 0x00, 0x13});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// The same for a forecast that only an action gives
TEST_F(TuyaWeatherTest, RequestWithoutEnableSendsTheForecastOfAnActionWithDays) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather({int_value("w.temp", 21), int_value("w.temp.1", 19)});
  });
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.temp.0", 0x00, {0x00, 0x00, 0x00, 0x15});
  put_entry(expected, "w.temp.1", 0x00, {0x00, 0x00, 0x00, 0x13});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, MalformedEnableTurnsTheServiceOff) {
  this->enable_({"w.temp"});
  // key length 5, one byte of key
  this->mcu_(WEATHER_ENABLE, {0x05, 'w'});
  EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x00, 0x01}));
  EXPECT_FALSE(this->sut_.send_weather({int_value("w.temp", 21)}));
  this->expect_nothing_sent_();
}

// Configured sources: a sensor is rounded to an integer, the wind speed is a string with one decimal
TEST_F(TuyaWeatherTest, SensorSourcesAreRoundedAndWindSpeedIsAString) {
  sensor::Sensor temp, wind;
  this->sut_.init_weather_sources(2, 0);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.windSpeed", &wind);
  temp.publish_state(-2.6f);
  wind.publish_state(3.5f);
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0xFF, 0xFF, 0xFF, 0xFD});
  put_entry(expected, "w.windSpeed", 0x01, {'3', '.', '5'});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, TextSensorSourceIsSentAsAString) {
  text_sensor::TextSensor dir;
  this->sut_.init_weather_sources(0, 1);
  this->sut_.add_weather_source("w.windDir", &dir);
  dir.publish_state("NE");
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.windDir", 0x01, {'N', 'E'});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A source without a state is left out and the answer does not start the request limit
TEST_F(TuyaWeatherTest, SourceWithoutAStateIsLeftOut) {
  sensor::Sensor temp, humidity;
  text_sensor::TextSensor dir;
  this->sut_.init_weather_sources(2, 1);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.humidity", &humidity);
  this->sut_.add_weather_source("w.windDir", &dir);
  temp.publish_state(21.0f);
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_FALSE(this->empty_warned_());
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
  // named in a warning once, until an answer has every source
  EXPECT_TRUE(this->empty_warned_());
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
  humidity.publish_state(50.0f);
  dir.publish_state("NE");
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_FALSE(this->empty_warned_());
}

// Each source has its own warned state: one that loses its value later is not hidden by another
TEST_F(TuyaWeatherTest, EmptySourcesAreTrackedOneByOne) {
  sensor::Sensor temp, humidity, pressure;
  this->sut_.init_weather_sources(3, 0);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.humidity", &humidity);
  this->sut_.add_weather_source("w.pressure", &pressure);
  temp.publish_state(21.0f);
  pressure.publish_state(1013.0f);
  EXPECT_EQ(this->request_(), 0x00);
  this->weather_frame_();
  const uint32_t first = this->empty_sources_();
  EXPECT_NE(first, 0u);
  humidity.publish_state(50.0f);
  pressure.publish_state(NAN);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x00);
  this->weather_frame_();
  EXPECT_NE(this->empty_sources_(), 0u);
  EXPECT_EQ(this->empty_sources_() & first, 0u);
}

TEST_F(TuyaWeatherTest, NoSourceWithAStateGetsFailureResult) {
  sensor::Sensor temp;
  text_sensor::TextSensor dir;
  this->sut_.init_weather_sources(1, 1);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.windDir", &dir);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// A text sensor state over 99 bytes is left out like a source without a state
TEST_F(TuyaWeatherTest, TextSensorStateOverTheLimitIsLeftOut) {
  sensor::Sensor temp;
  text_sensor::TextSensor tips;
  this->sut_.init_weather_sources(1, 1);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.tips", &tips);
  temp.publish_state(21.0f);
  tips.publish_state(std::string(5000, 'a'));
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  EXPECT_NE(this->empty_sources_(), 0u);
}

// A tuya.send_weather inside the write of the header does not take the payload of that frame
TEST_F(TuyaWeatherTest, SendInsideTheHeaderWriteKeepsThePayload) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  bool done = false;
  // the first part of the frame is its header
  this->uart_.room = 6;
  this->uart_.on_write = [this, &done] {
    const Bytes &tx = this->uart_.tx;
    if (done || tx.size() < 6 || tx[tx.size() - 6] != 0x55 || tx[tx.size() - 3] != WEATHER_DATA)
      return;
    done = true;
    this->uart_.room = 4096;
    EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 22)}));
  };
  EXPECT_EQ(this->request_(), 0x00);
  Bytes first{0x01}, second{0x01};
  put_entry(first, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  put_entry(second, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x16});
  EXPECT_EQ(this->weather_frame_(), first);
  EXPECT_TRUE(done);
  EXPECT_EQ(this->weather_frame_(), second);
  this->uart_.on_write = nullptr;
}

// An answer acknowledged before a new key list does not answer a request after that list
TEST_F(TuyaWeatherTest, AnswerAcknowledgedBeforeANewKeyListDoesNotAnswerARequest) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->enable_({"w.temp"});
  this->weather_frame_();
  this->enable_({"w.humidity"});
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// No key list and no forecast key: the frame size is counted without the day
TEST_F(TuyaWeatherTest, FrameSizeIsCountedWithoutTheDayWithoutAKeyList) {
  bool sent = false;
  this->sut_.add_on_weather_request_callback([this, &sent](const std::vector<std::string> &) {
    sent = this->sut_.send_weather(
        {string_value("w.conditionNum", std::string(99, 'a')), string_value("w.condition", std::string(99, 'b')),
         string_value("w.tips", std::string(99, 'c')), string_value("w.windDir", std::string(99, 'd')),
         string_value("w.sunrise", std::string(99, 'e')), string_value("w.sunset", std::string(99, 'f')),
         string_value("w.pm25", std::string(99, 'g')), string_value("w.aqi", std::string(99, 'h')),
         string_value("w.realFeel", std::string(99, 'i')), int_value("w.temp", 21)});
  });
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_().size(), 1010u);
  EXPECT_TRUE(sent);
}

TEST_F(TuyaWeatherTest, SensorOutOfTheInt32RangeIsLeftOut) {
  sensor::Sensor pressure, humidity;
  this->sut_.init_weather_sources(2, 0);
  this->sut_.add_weather_source("w.pressure", &pressure);
  this->sut_.add_weather_source("w.humidity", &humidity);
  pressure.publish_state(3e9f);
  humidity.publish_state(49.5f);
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.humidity", 0x00, {0x00, 0x00, 0x00, 0x32});
  EXPECT_EQ(this->weather_frame_(), expected);
}

TEST_F(TuyaWeatherTest, WindSpeedThatDoesNotFitIsLeftOut) {
  sensor::Sensor wind, humidity;
  this->sut_.init_weather_sources(2, 0);
  this->sut_.add_weather_source("w.windSpeed", &wind);
  this->sut_.add_weather_source("w.humidity", &humidity);
  wind.publish_state(1e20f);
  humidity.publish_state(50.0f);
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.humidity", 0x00, {0x00, 0x00, 0x00, 0x32});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A value of the automation wins over the source for the same key
TEST_F(TuyaWeatherTest, AutomationValueReplacesTheSource) {
  sensor::Sensor temp, humidity;
  this->sut_.init_weather_sources(2, 0);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.humidity", &humidity);
  temp.publish_state(21.0f);
  humidity.publish_state(50.0f);
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 5)}); });
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x05});
  put_entry(expected, "w.humidity", 0x00, {0x00, 0x00, 0x00, 0x32});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A source without a state for a key the MCU did not ask for leaves the answer complete: the limit starts
TEST_F(TuyaWeatherTest, UnrequestedSourceWithoutAStateKeepsTheAnswerComplete) {
  sensor::Sensor temp, humidity;
  this->sut_.init_weather_sources(2, 0);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.humidity", &humidity);
  temp.publish_state(21.0f);
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  this->enable_({"w.temp"});
  EXPECT_EQ(this->weather_frame_(), expected);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_(), expected);
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// A request before the initialization is refused without counting as an empty request
TEST_F(TuyaWeatherTest, RequestBeforeTheInitializationIsNotAnEmptyRequest) {
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  this->before_init_done_();
  EXPECT_EQ(this->request_(), 0x01);
  EXPECT_FALSE(this->update_empty_());
}

// Sources whose key the MCU did not ask for are counted for the warning at the enable request
TEST_F(TuyaWeatherTest, SourcesTheMcuDidNotAskForAreCounted) {
  sensor::Sensor humidity;
  this->sut_.init_weather_sources(1, 0);
  this->sut_.add_weather_source("w.humidity", &humidity);
  humidity.publish_state(50.0f);
  this->enable_({"w.temp"});
  this->expect_nothing_sent_();
  EXPECT_EQ(this->unrequested_(), 1u);
}

// A key given twice in one request keeps its first value
TEST_F(TuyaWeatherTest, KeyGivenTwiceInARequestKeepsTheFirstValue) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 5)}));
    // not taken: on_error runs
    EXPECT_FALSE(this->sut_.send_weather({int_value("w.temp", 9)}));
  });
  EXPECT_EQ(this->request_(), 0x00);
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x05});
  EXPECT_EQ(this->weather_frame_(), expected);
}

// A UART that takes no bytes: the frame and a command queued meanwhile wait. When the UART takes bytes again the
// frame is written to its end ahead of that command, so the MCU parser does not fill it from the command
TEST_F(TuyaWeatherTest, FrameTheUartDoesNotTakeIsFinishedBeforeTheNextCommand) {
  this->uart_.room = 0;
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  EXPECT_EQ(this->request_(), 0x00);
  this->mcu_(WIFI_RSSI, {});
  // past the time on the wire and two reply waits
  this->pump_(3 * PAST_RECEIVE_TIMEOUT_MS);
  // nothing of the frame was written, its header waits too
  EXPECT_TRUE(this->uart_.tx.empty());
  EXPECT_TRUE(this->sut_.status_has_warning());
  this->uart_.room = 4096;
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  // the ack ends the stall, also before the end of the frame by the baud estimate
  EXPECT_FALSE(this->sut_.status_has_warning());
  EXPECT_EQ(this->sent_(WIFI_RSSI).size(), 1u);
}

// A restart of the MCU clears the status warning; a frame the UART still does not take sets it again
TEST_F(TuyaWeatherTest, StalledFrameKeepsTheWarningWhenTheMcuRestarts) {
  this->uart_.room = 0;
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  EXPECT_EQ(this->request_(), 0x00);
  this->pump_(3 * PAST_RECEIVE_TIMEOUT_MS);
  ASSERT_TRUE(this->sut_.status_has_warning());
  this->mcu_(HEARTBEAT, {0x00});
  this->pump_(20);
  EXPECT_TRUE(this->sut_.status_has_warning());
  EXPECT_TRUE(this->uart_.tx.empty());
  this->uart_.room = 4096;
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->sent_(WEATHER_DATA), expected);
}

// The lost callback of send_weather() (on_error of tuya.send_weather) runs once for values the MCU does not ack
TEST_F(TuyaWeatherTest, ValuesWithoutAnAckRunTheLostCallback) {
  auto lost = std::make_shared<int>(0);
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21)}, [lost] { (*lost)++; }));
  this->sent_(WEATHER_DATA);
  EXPECT_EQ(*lost, 0);
  this->lose_frame_();
  App.scheduler.call(millis());
  EXPECT_EQ(*lost, 1);
}

// An acknowledged frame of values runs no callback
TEST_F(TuyaWeatherTest, AcknowledgedValuesDoNotRunTheLostCallback) {
  auto lost = std::make_shared<int>(0);
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21)}, [lost] { (*lost)++; }));
  this->weather_frame_();
  this->mcu_(HEARTBEAT, {0x00});
  App.scheduler.call(millis());
  EXPECT_EQ(*lost, 0);
}

// A call that left a value out has reported its error when it returned: the loss of its frame reports none
TEST_F(TuyaWeatherTest, ValuesLeftOutDoNotRunTheLostCallback) {
  auto lost = std::make_shared<int>(0);
  this->enable_({});
  const std::vector<TuyaWeatherValue> values{int_value("w.temp", 21), string_value("w.tips", std::string(100, 'x'))};
  EXPECT_FALSE(this->sut_.send_weather(values, [lost] { (*lost)++; }));
  this->mcu_(HEARTBEAT, {0x00});
  App.scheduler.call(millis());
  EXPECT_EQ(*lost, 0);
}

// Values dropped by a restart of the MCU run the lost callback; a restart with no values queued does not
TEST_F(TuyaWeatherTest, ValuesDroppedByARestartRunTheLostCallback) {
  auto lost = std::make_shared<int>(0);
  this->enable_({});
  EXPECT_TRUE(this->sut_.send_weather({int_value("w.temp", 21)}, [lost] { (*lost)++; }));
  this->mcu_(HEARTBEAT, {0x00});
  App.scheduler.call(millis());
  EXPECT_EQ(*lost, 1);
  this->mcu_(HEARTBEAT, {0x00});
  App.scheduler.call(millis());
  EXPECT_EQ(*lost, 1);
}

// Without update_interval an answer to the enable request that left a source out is tried again
TEST_F(TuyaWeatherTest, IncompleteEnableAnswerIsTriedAgain) {
  sensor::Sensor temp, humidity;
  this->sut_.init_weather_sources(2, 0);
  this->sut_.add_weather_source("w.temp", &temp);
  this->sut_.add_weather_source("w.humidity", &humidity);
  temp.publish_state(21.0f);
  this->enable_({});
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  humidity.publish_state(50.0f);
  // the timer runs first after a short offset: that tick does nothing
  this->retry_();
  this->retry_();
  put_entry(expected, "w.humidity", 0x00, {0x00, 0x00, 0x00, 0x32});
  EXPECT_EQ(this->weather_frame_(), expected);
  EXPECT_FALSE(this->stop_retry_());
}

// A new key list while the last try for the old one waits for its ack starts the count of tries again:
// the request after it is served by a retry, whose ack starts the 20 min limit
TEST_F(TuyaWeatherTest, NewKeyListDuringTheLastTryServesTheRequest) {
  this->sut_.add_on_weather_request_callback([this](const std::vector<std::string> &) {
    this->sut_.send_weather({string_value("w.conditionNum", std::string(100, 'a')), int_value("w.temp", 21)});
  });
  EXPECT_EQ(this->request_(), 0x00);
  this->weather_frame_();
  for (int i = 0; i < MAX_RETRIES; i++) {
    this->retry_();
    this->retry_();
    if (i + 1 < MAX_RETRIES) {
      this->weather_frame_();
    } else {
      this->sent_(WEATHER_DATA);
    }
  }
  // the too long value is not asked for any more: the answer is complete
  this->mcu_(WEATHER_ENABLE, {0x06, 'w', '.', 't', 'e', 'm', 'p'});
  this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
  this->mcu_(WEATHER_DATA, {});
  EXPECT_EQ(this->sent_(WEATHER_ENABLE), (Bytes{0x01, 0x00}));
  EXPECT_EQ(this->sent_(EXTENDED_SERVICES), (Bytes{REQUEST_WEATHER, 0x00}));
  this->retry_();
  this->retry_();
  this->weather_frame_();
  this->advance_(PAST_DEBOUNCE_MS);
  EXPECT_EQ(this->request_(), 0x01);
  this->expect_nothing_sent_();
}

// A too long forecast value is not sent, so it does not make the frame a forecast: no day is counted for the others
TEST_F(TuyaWeatherTest, RefusedForecastValueDoesNotAddTheDayToTheFrameSize) {
  bool sent = true;
  this->sut_.add_on_weather_request_callback([this, &sent](const std::vector<std::string> &) {
    sent = this->sut_.send_weather(
        {string_value("w.conditionNum", std::string(99, 'a')), string_value("w.condition", std::string(99, 'b')),
         string_value("w.tips", std::string(99, 'c')), string_value("w.windDir", std::string(99, 'd')),
         string_value("w.sunrise", std::string(99, 'e')), string_value("w.sunset", std::string(99, 'f')),
         string_value("w.pm25", std::string(99, 'g')), string_value("w.aqi", std::string(99, 'h')),
         string_value("w.realFeel", std::string(99, 'i')), int_value("w.temp", 21),
         string_value("w.condition.1", std::string(100, 'z'))});
  });
  EXPECT_EQ(this->request_(), 0x00);
  EXPECT_EQ(this->weather_frame_().size(), 1010u);
  EXPECT_FALSE(sent);
}

// Requests of the MCU while the UART takes no bytes are dropped: their answers would only add to the queue
TEST_F(TuyaWeatherTest, RequestsWhileTheUartTakesNoBytesAreDropped) {
  this->uart_.room = 0;
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  EXPECT_EQ(this->request_(), 0x00);
  this->pump_(3 * PAST_RECEIVE_TIMEOUT_MS);
  ASSERT_TRUE(this->sut_.status_has_warning());
  for (int i = 0; i < 3; i++) {
    this->mcu_(EXTENDED_SERVICES, {REQUEST_WEATHER});
    this->mcu_(WEATHER_ENABLE, {});
  }
  this->uart_.room = 4096;
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  this->expect_nothing_sent_();
}

// Another extended service asked for while the UART takes no bytes is not dropped: its answer follows the frame
TEST_F(TuyaWeatherTest, OtherExtendedServiceIsAnsweredAfterAStalledFrame) {
  this->uart_.room = 0;
  this->sut_.add_on_weather_request_callback(
      [this](const std::vector<std::string> &) { this->sut_.send_weather({int_value("w.temp", 21)}); });
  EXPECT_EQ(this->request_(), 0x00);
  this->pump_(3 * PAST_RECEIVE_TIMEOUT_MS);
  ASSERT_TRUE(this->sut_.status_has_warning());
  this->mcu_(EXTENDED_SERVICES, {RESET_NOTIFICATION});
  this->uart_.room = 4096;
  Bytes expected{0x01};
  put_entry(expected, "w.temp", 0x00, {0x00, 0x00, 0x00, 0x15});
  EXPECT_EQ(this->weather_frame_(), expected);
  EXPECT_EQ(this->sent_(EXTENDED_SERVICES), (Bytes{RESET_NOTIFICATION, 0x00}));
}

}  // namespace esphome::tuya::testing
