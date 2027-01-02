#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <utility>
#include <vector>

#include "esphome/components/climate/climate.h"
#include "esphome/core/application.h"

namespace esphome::daikin_madoka {

// The host scheduler reads the system clock. Use a manual clock for this driver's named timeouts.
class PollingComponent : public esphome::PollingComponent {
 public:
  void advance(uint32_t ms) {
    const uint32_t end = this->now_ + ms;
    while (!this->timers_.empty()) {
      auto next = std::min_element(this->timers_.begin(), this->timers_.end(),
                                   [](const auto &a, const auto &b) { return a.second.at < b.second.at; });
      if (next->second.at > end)
        break;
      this->now_ = next->second.at;
      auto callback = std::move(next->second.callback);
      this->timers_.erase(next);
      callback();
    }
    this->now_ = end;
  }
  bool has_timeout_in(uint32_t ms) const {
    return std::any_of(this->timers_.begin(), this->timers_.end(),
                       [&](const auto &entry) { return entry.second.at == this->now_ + ms; });
  }

 protected:
  struct Timer {
    uint32_t at;
    std::function<void()> callback;
  };
  void set_timeout(uint32_t id, uint32_t ms, std::function<void()> callback) {
    this->timers_[id] = {this->now_ + ms, std::move(callback)};
  }
  void cancel_timeout(uint32_t id) { this->timers_.erase(id); }

  uint32_t now_{0};
  std::map<uint32_t, Timer> timers_;
};

}  // namespace esphome::daikin_madoka

#define DAIKIN_MADOKA_TEST_BLE
#define USE_ESP32
// NOLINTNEXTLINE(bugprone-suspicious-include): run the ESP32 driver against the host BLE double.
#include "esphome/components/daikin_madoka/daikin_madoka.cpp"
#undef USE_ESP32
#undef DAIKIN_MADOKA_TEST_BLE

namespace esphome::daikin_madoka::testing {

class MadokaReadback : public ::testing::Test {
 protected:
  ble_client::BLEClient client_;
  DaikinMadoka unit_;

  void connect() {
    esp_ble_gap_cb_param_t auth{};
    auth.ble_security.auth_cmpl.success = true;
    this->unit_.gap_event_handler(ESP_GAP_BLE_AUTH_CMPL_EVT, &auth);
    esp_ble_gattc_cb_param_t reg{};
    reg.reg_for_notify.handle = 1;
    this->unit_.gattc_event_handler(ESP_GATTC_REG_FOR_NOTIFY_EVT, 0, &reg);
    this->unit_.advance(300);
  }

  void SetUp() override {
    this->unit_.set_ble_client_parent(&this->client_);
    this->connect();
    this->expect_poll();
  }

  void expect_commands(const std::vector<uint16_t> &expected) {
    EXPECT_EQ(this->client_.commands, expected);
    this->client_.commands.clear();
  }

  void expect_poll() {
    this->expect_commands({CMD_GET_SETTING_STATUS, CMD_GET_OPERATION_MODE, CMD_GET_SETPOINT, CMD_GET_FAN_SPEED,
                           CMD_GET_SENSOR_INFORMATION});
  }

  void expect_one_follow_up() {
    this->unit_.advance(1);
    EXPECT_EQ(this->client_.commands, std::vector<uint16_t>{CMD_GET_SETTING_STATUS});
    this->unit_.advance(10000);
    this->expect_poll();
  }

  // Start at the accepted power write. The first poll follows the 200 ms cooldown.
  void expect_power_readbacks() {
    this->unit_.advance(200);
    EXPECT_EQ(this->client_.commands, std::vector<uint16_t>{CMD_GET_SETTING_STATUS});
    this->unit_.advance(1999 - 200);
    this->expect_poll();
    this->expect_one_follow_up();
  }

  void notify(uint16_t command, uint8_t id, uint8_t value) {
    const auto bytes = decode_value<uint16_t>(command);
    std::array<uint8_t, 8> chunk{0, 7, 0, bytes[0], bytes[1], id, 1, value};
    esp_ble_gattc_cb_param_t event{};
    event.notify = {1, chunk.data(), chunk.size()};
    this->unit_.gattc_event_handler(ESP_GATTC_NOTIFY_EVT, 0, &event);
  }

  void reply_to_poll(bool power) {
    this->expect_poll();
    this->notify(CMD_GET_SETTING_STATUS, 0x20, power);
    this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);  // Madoka wire value for Heat
    this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 22);
  }
};

TEST_F(MadokaReadback, FollowUpPublishesTheNewModeAfterAStaleFirstReply) {
  std::vector<climate::ClimateMode> published;
  this->unit_.add_on_state_callback([&](climate::Climate &state) { published.push_back(state.mode); });
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  this->unit_.advance(600);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETTING_STATUS});
  this->unit_.advance(400);
  this->reply_to_poll(false);
  EXPECT_EQ(published, std::vector<climate::ClimateMode>{climate::CLIMATE_MODE_OFF});
  this->unit_.advance(1800);
  this->reply_to_poll(true);
  this->unit_.advance(10000);
  EXPECT_EQ(published, (std::vector<climate::ClimateMode>{climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT}));
  EXPECT_TRUE(this->client_.commands.empty());
}

TEST_F(MadokaReadback, PowerOffReadsImmediatelyAndOnceMoreAfterTwoSeconds) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  this->expect_power_readbacks();
}

TEST_F(MadokaReadback, PowerReplacesTheModeDeadline) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  EXPECT_TRUE(this->unit_.has_timeout_in(2000));
  this->unit_.advance(600);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETTING_STATUS});
  this->expect_power_readbacks();
}

TEST_F(MadokaReadback, RepeatedCallsShareOneDeadline) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  this->unit_.advance(600);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETTING_STATUS});
  this->unit_.advance(500);
  this->expect_poll();
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  this->expect_power_readbacks();
}

TEST_F(MadokaReadback, RejectedPowerWriteOnlyStartsTimerOnSuccessfulRetry) {
  this->client_.accept = false;
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  EXPECT_FALSE(this->unit_.has_timeout_in(2000));
  EXPECT_TRUE(this->client_.commands.empty());
  this->client_.accept = true;
  this->unit_.advance(200);
  this->expect_commands({CMD_SET_SETTING_STATUS});
  this->expect_power_readbacks();
}

TEST_F(MadokaReadback, FanAndTemperatureOnlyTriggerTheImmediatePoll) {
  this->unit_.make_call()
      .set_target_temperature_low(19)
      .set_target_temperature_high(24)
      .set_fan_mode(climate::CLIMATE_FAN_LOW)
      .perform();
  this->unit_.advance(400);
  this->expect_commands({CMD_SET_SETPOINT, CMD_SET_FAN_SPEED});
  this->unit_.advance(10000);
  this->expect_poll();
}

TEST_F(MadokaReadback, FanChangeKeepsPendingPowerDeadline) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  this->unit_.advance(1000);
  this->expect_poll();
  this->unit_.make_call().set_fan_mode(climate::CLIMATE_FAN_LOW).perform();
  this->expect_commands({CMD_SET_FAN_SPEED});
  this->unit_.advance(999);
  this->expect_poll();
  this->expect_one_follow_up();
}

TEST_F(MadokaReadback, DisconnectCancelsTheReadAcrossReconnection) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  this->unit_.advance(1000);
  this->expect_poll();
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->unit_.gattc_event_handler(ESP_GATTC_DISCONNECT_EVT, 0, nullptr);
  this->connect();
  this->unit_.advance(10000);
  this->expect_poll();  // Registration only
}

TEST_F(MadokaReadback, FollowUpWaitsForAnActivePollToFinish) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  this->unit_.advance(1900);
  this->expect_poll();
  this->unit_.update();
  this->unit_.advance(249);  // Five GETs paced 50 ms apart
  this->expect_poll();
  this->expect_one_follow_up();
}

class MadokaHours : public MadokaReadback {
 protected:
  sensor::Sensor indoor_;
  sensor::Sensor fan_;
  sensor::Sensor power_;

  void SetUp() override {
    this->unit_.set_ble_client_parent(&this->client_);
    this->unit_.set_indoor_hours_sensor(&this->indoor_);
    this->unit_.set_fan_hours_sensor(&this->fan_);
    this->unit_.set_power_hours_sensor(&this->power_);
  }

  void start(bool request = true) {
    if (request)
      this->unit_.enable_hour_request();
    this->connect();
    this->expect_poll();
    this->notify(CMD_GET_FAN_SPEED, 0x20, 3);
    this->unit_.advance(6400);  // connect() used the first 300 ms
    this->expect_commands({CMD_GET_HOURS});
  }

  void reply(std::initializer_list<uint8_t> args, uint16_t cmd = CMD_GET_HOURS) {
    const auto bytes = decode_value<uint16_t>(cmd);
    std::vector<uint8_t> chunk{0, static_cast<uint8_t>(4 + args.size()), 0, bytes[0], bytes[1]};
    chunk.insert(chunk.end(), args);
    this->deliver_chunk(chunk);
  }

  void deliver_chunk(std::vector<uint8_t> chunk) {
    esp_ble_gattc_cb_param_t event{};
    event.notify = {1, chunk.data(), static_cast<uint16_t>(chunk.size())};
    this->unit_.gattc_event_handler(ESP_GATTC_NOTIFY_EVT, 0, &event);
  }

  void request_access() {
    this->reply({2, 0, 0x40, 0});
    this->unit_.advance(8299);
    EXPECT_EQ(this->attempts(), 0);
    this->unit_.advance(1);
    EXPECT_EQ(this->attempts(), 1);
  }

  int attempts() const {
    const std::vector<uint8_t> request{0, 7, 0, 0x41, 0x12, 0xFE, 1, 1};
    return std::count(this->client_.frames.begin(), this->client_.frames.end(), request);
  }
  int reads() const { return std::count(this->client_.commands.begin(), this->client_.commands.end(), CMD_GET_HOURS); }
};

TEST_F(MadokaHours, EmptyReplyRequiresOptIn) {
  this->start(false);
  this->reply({2, 0, 0x40, 0});
  this->unit_.advance(360000);
  EXPECT_EQ(this->attempts(), 0);
  EXPECT_GT(this->reads(), 3);
}

TEST_F(MadokaHours, SilenceAndUnsolicitedEmptiesNeverTriggerAccess) {
  this->unit_.enable_hour_request();
  this->unit_.set_hours_start_delay(38400);
  this->connect();
  this->reply({2, 0, 0x40, 0});
  this->reply({0x20, 1, 3, 0x21, 1}, CMD_GET_FAN_SPEED);  // Truncated second speed
  this->unit_.advance(64699);
  this->expect_poll();  // No fan reply yet
  this->unit_.advance(360000);
  EXPECT_GT(this->reads(), 3);
  EXPECT_EQ(this->attempts(), 0);
}

TEST_F(MadokaHours, DelayedSingleCounterDoesNotRequestAccessAfterAValidRead) {
  this->unit_.set_fan_hours_sensor(nullptr);
  this->unit_.set_power_hours_sensor(nullptr);
  this->unit_.set_hours_start_delay(38400);
  this->unit_.enable_hour_request();
  this->connect();
  this->notify(CMD_GET_FAN_SPEED, 0x20, 1);
  this->unit_.advance(38099);
  this->expect_poll();
  this->unit_.advance(1);
  this->expect_commands({CMD_GET_HOURS});
  this->reply({2, 0, 0x40, 0});
  this->reply({2, 1, 0, 0x40, 4, 0x56, 4, 0, 0});
  this->unit_.advance(3599999);
  EXPECT_EQ(this->indoor_.state, 1110);
  EXPECT_EQ(this->attempts(), 0);
  EXPECT_EQ(this->reads(), 0);
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->unit_.gattc_event_handler(ESP_GATTC_CLOSE_EVT, 0, nullptr);
  this->unit_.advance(1);
  EXPECT_TRUE(std::isnan(this->indoor_.state));
  EXPECT_EQ(this->reads(), 0);
}

TEST_F(MadokaHours, MissingAcknowledgementAndInvalidCountersAllowOnlyThreeAttempts) {
  this->start();
  this->request_access();
  this->unit_.advance(300);
  EXPECT_EQ(this->client_.frames.back(), (std::vector<uint8_t>{0, 13, 0, 1, 0x12, 2, 1, 0, 0x40, 0, 0x41, 0, 0x42, 0}));
  this->reply({0xFE, 1}, CMD_REQUEST_HOURS);           // Truncated acknowledgement
  this->reply({2, 1, 0, 0x40, 4, 42, 0, 0, 0, 0x41});  // Truncated second field
  this->reply({2, 1, 1, 0x40, 4, 42, 0, 0, 0});        // Another unit
  this->reply({2, 1, 0, 0x40, 2, 42, 0});
  this->reply({2, 1, 0, 0x40, 4, 0xFF, 0xFF, 0xFF, 0xFF});
  EXPECT_FALSE(this->indoor_.has_state());
  EXPECT_EQ(this->unit_.hour_ack_count(), 0u);
  EXPECT_EQ(this->unit_.hour_valid_count(), 0u);
  for (auto delay : {29700, 90000}) {
    const auto before = this->attempts();
    this->unit_.advance(delay - 1);
    EXPECT_EQ(this->attempts(), before);
    this->unit_.advance(1);
    EXPECT_EQ(this->attempts(), before + 1);
  }
  const auto reads = this->reads();
  this->unit_.advance(3600000);
  EXPECT_EQ(this->attempts(), 3);
  EXPECT_GT(this->reads(), reads);
}

TEST_F(MadokaHours, RejectedWritesCountWithoutQueueRetries) {
  this->start();
  this->client_.accept = false;
  this->request_access();
  this->unit_.advance(29999);
  EXPECT_EQ(this->attempts(), 1);
  this->unit_.advance(360000);
  EXPECT_EQ(this->attempts(), 3);
  EXPECT_EQ(this->unit_.hour_session_count(), 0u);
  EXPECT_EQ(this->unit_.hour_group_count(), 0u);
  this->client_.accept = true;
  this->unit_.update();
  this->unit_.advance(300);
  this->expect_poll();
}

TEST_F(MadokaHours, PollDefersRetryAndLateAcknowledgementCancelsIt) {
  this->start();
  this->request_access();
  this->unit_.advance(29999);
  this->unit_.update();
  this->unit_.advance(500);
  EXPECT_EQ(this->attempts(), 1);
  this->unit_.advance(1);
  EXPECT_EQ(this->attempts(), 2);
  this->unit_.advance(89999);
  this->notify(CMD_REQUEST_HOURS, 0xFE, 1);
  EXPECT_EQ(this->unit_.hour_ack_count(), 1u);
  const auto reads = this->reads();
  this->unit_.advance(360000);
  EXPECT_EQ(this->attempts(), 2);
  EXPECT_GT(this->reads(), reads);
}

TEST_F(MadokaHours, PartialReplyProvesAccessAndOnlyRefreshesItsOwnExpiry) {
  this->start();
  this->request_access();
  this->unit_.advance(300);
  this->reply({2, 1, 0, 0x41, 4, 42, 0, 0, 0});
  EXPECT_EQ(this->fan_.state, 42);
  EXPECT_FALSE(this->indoor_.has_state());
  const auto reads = this->reads();
  this->unit_.advance(1500);
  EXPECT_EQ(this->reads(), reads + 1);
  this->reply({2, 1, 0, 0x40, 4, 0, 0, 0, 0, 0x42, 4, 0x8C, 0x73, 0, 0});
  EXPECT_EQ(this->indoor_.state, 0);
  EXPECT_EQ(this->power_.state, 29580);
  EXPECT_EQ(this->unit_.hour_group_count(), 2u);
  EXPECT_EQ(this->unit_.hour_valid_count(), 3u);  // Count each field, even when two arrive in one reply.
  this->unit_.advance(3599999);
  EXPECT_EQ(this->reads(), reads + 1);
  this->unit_.advance(1);
  EXPECT_EQ(this->reads(), reads + 2);
  this->reply({2, 1, 0, 0x41, 4, 43, 0, 0, 0});
  this->unit_.advance(7200000);
  EXPECT_TRUE(std::isnan(this->indoor_.state));
  EXPECT_TRUE(std::isnan(this->power_.state));
  EXPECT_EQ(this->fan_.state, 43);
  EXPECT_EQ(this->attempts(), 1);
}

TEST_F(MadokaHours, GroupRetryDiscardsStaleTrailingChunk) {
  this->start();
  this->request_access();
  this->unit_.advance(300);
  ASSERT_EQ(this->unit_.hour_group_count(), 1u);
  // Only chunk 1 arrived for the first 25-byte reply. It contains powered hours.
  this->deliver_chunk({1, 0x42, 4, 17, 0, 0, 0});
  this->unit_.advance(1500);
  ASSERT_EQ(this->unit_.hour_group_count(), 2u);
  this->deliver_chunk({0, 25, 0, 1, 0x12, 2, 1, 0, 0x40, 4, 50, 0, 0, 0, 0x41, 4, 42, 0, 0, 0});
  EXPECT_EQ(this->unit_.hour_valid_count(), 0u);
  EXPECT_FALSE(this->power_.has_state());
  // Only the matching tail can complete this reply or refresh any field.
  this->deliver_chunk({1, 0x42, 4, 23, 0, 0, 0});
  EXPECT_EQ(this->unit_.hour_valid_count(), 3u);
  EXPECT_EQ(this->indoor_.state, 50);
  EXPECT_EQ(this->fan_.state, 42);
  EXPECT_EQ(this->power_.state, 23);
}

TEST_F(MadokaHours, ReauthenticationPreservesTheBudgetAndReplacesTheDeadline) {
  this->start();
  this->request_access();
  this->unit_.advance(29999);
  esp_ble_gap_cb_param_t auth{};
  auth.ble_security.auth_cmpl.success = true;
  this->unit_.gap_event_handler(ESP_GAP_BLE_AUTH_CMPL_EVT, &auth);
  this->notify(CMD_GET_FAN_SPEED, 0x20, 3);
  this->unit_.advance(29999);
  EXPECT_EQ(this->attempts(), 1);
  this->unit_.advance(1);
  EXPECT_EQ(this->attempts(), 2);
  this->unit_.advance(360000);
  EXPECT_EQ(this->attempts(), 3);
}

TEST_F(MadokaHours, DisconnectCancelsRetriesAndTheNewLinkGetsItsOwnBudget) {
  this->start();
  this->request_access();
  this->unit_.advance(29999);
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->unit_.gattc_event_handler(ESP_GATTC_DISCONNECT_EVT, 0, nullptr);
  this->client_.commands.clear();
  this->unit_.advance(360000);
  EXPECT_TRUE(this->client_.commands.empty());
  this->start();
  this->reply({2, 0, 0x40, 0});
  this->unit_.advance(360000);
  EXPECT_EQ(this->attempts(), 4);
  EXPECT_EQ(this->unit_.hour_empty_count(), 2u);
  EXPECT_EQ(this->unit_.hour_session_count(), 4u);
}

TEST_F(MadokaHours, DisabledBluetoothWithoutDisconnectStopsBackgroundReads) {
  this->start();
  this->request_access();
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->client_.commands.clear();
  this->unit_.advance(360000);
  EXPECT_TRUE(this->client_.commands.empty());
}

}  // namespace esphome::daikin_madoka::testing
#endif
