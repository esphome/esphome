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
#define USE_DAIKIN_MADOKA_READINGS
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

  void targets() {
    // Cooling 24 °C and heating 19 °C, both encoded with seven fractional bits.
    std::array<uint8_t, 13> chunk{0, 12, 0, 0, 0x40, 0x20, 2, 12, 0, 0x21, 2, 9, 128};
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

TEST_F(MadokaReadback, RoomAndClimateAgreeOnSignedAndUnavailableTemperatures) {
  sensor::Sensor room;
  this->unit_.enable_readings();
  this->unit_.set_room_temperature_sensor(&room);
  this->connect();
  this->expect_poll();
  for (uint8_t marker : {0x7F, 0xFF}) {
    this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 0x85);
    EXPECT_EQ(room.get_state(), -5);
    EXPECT_EQ(this->unit_.current_temperature, -5);
    this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, marker);
    EXPECT_FALSE(room.has_state());
    EXPECT_TRUE(std::isnan(this->unit_.current_temperature));
  }
}

TEST_F(MadokaReadback, ClimateOnlyDoesNotScheduleFallbackReads) {
  this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 0x85);
  this->unit_.advance(60000);
  this->expect_commands({});
  EXPECT_EQ(this->unit_.current_temperature, 0x85);
}

TEST_F(MadokaReadback, FreshReportsPostponeFallbackAndExpiryTogether) {
  sensor::Sensor room;
  this->unit_.enable_readings();
  this->unit_.set_room_temperature_sensor(&room);
  this->connect();
  this->expect_poll();
  this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 22);
  this->unit_.advance(10000);
  this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 21);
  this->unit_.advance(23999);
  this->expect_commands({});
  this->unit_.advance(1);
  this->expect_commands({CMD_GET_SENSOR_INFORMATION});
  this->unit_.advance(20999);
  EXPECT_EQ(this->unit_.current_temperature, 21);
  EXPECT_TRUE(room.has_state());
  this->unit_.advance(1);
  EXPECT_TRUE(std::isnan(this->unit_.current_temperature));
  EXPECT_FALSE(room.has_state());
  this->client_.commands.clear();
  this->unit_.advance(60000);
  this->expect_commands({});
}

TEST_F(MadokaReadback, RejectedFallbackDoesNotBlockOff) {
  this->unit_.enable_readings();
  this->connect();
  this->expect_poll();
  this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 22);
  this->client_.accept = false;
  this->unit_.advance(24100);
  this->client_.accept = true;
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
}

TEST_F(MadokaReadback, MissingSetpointsInvalidateTheNumbersAndClimateTogether) {
  sensor::Sensor cool;
  this->unit_.enable_readings();
  this->unit_.set_cooling_target_sensor(&cool);
  this->connect();
  this->expect_poll();
  this->targets();
  ASSERT_TRUE(cool.has_state());
  this->notify(CMD_GET_SETPOINT, 0x31, 2);
  EXPECT_FALSE(cool.has_state());
  EXPECT_TRUE(std::isnan(this->unit_.target_temperature_low));
  EXPECT_TRUE(std::isnan(this->unit_.target_temperature_high));
}

TEST_F(MadokaReadback, ExpiredModeAndPowerCannotInterpretFreshReplies) {
  binary_sensor::BinarySensor power;
  text_sensor::TextSensor heat;
  this->unit_.enable_readings();
  this->unit_.set_power_binary_sensor(&power);
  this->unit_.set_heating_fan_text_sensor(&heat);
  this->connect();
  this->expect_poll();
  this->notify(CMD_GET_SETTING_STATUS, 0x20, 1);
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);
  this->notify(CMD_GET_FAN_SPEED, 0x21, 1);
  this->targets();
  EXPECT_EQ(this->unit_.target_temperature_low, 19);
  EXPECT_EQ(this->unit_.target_temperature_high, 24);
  EXPECT_EQ(this->unit_.mode, climate::CLIMATE_MODE_HEAT);
  ASSERT_TRUE(heat.has_state());
  this->unit_.advance(25000);
  EXPECT_NE(std::find(this->client_.commands.begin(), this->client_.commands.end(), CMD_GET_OPERATION_MODE),
            this->client_.commands.end());
  this->unit_.advance(20000);
  EXPECT_FALSE(power.has_state());
  EXPECT_FALSE(heat.has_state());
  EXPECT_TRUE(std::isnan(this->unit_.target_temperature_low));
  EXPECT_TRUE(std::isnan(this->unit_.target_temperature_high));
  this->notify(CMD_GET_FAN_SPEED, 0x21, 5);
  EXPECT_EQ(this->unit_.fan_mode, climate::CLIMATE_FAN_LOW);
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 3);
  EXPECT_EQ(this->unit_.mode, climate::CLIMATE_MODE_HEAT);
  this->notify(CMD_GET_SETTING_STATUS, 0x20, 1);
  EXPECT_EQ(this->unit_.mode, climate::CLIMATE_MODE_COOL);
}

TEST_F(MadokaReadback, MissingDisconnectCancelsAllReadingsEvenWithOnlyConnectivityConfigured) {
  binary_sensor::BinarySensor connected;
  this->unit_.enable_readings();
  this->unit_.set_controller_connected_binary_sensor(&connected);
  this->connect();
  this->expect_poll();
  ASSERT_TRUE(connected.get_state());
  this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 22);
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->unit_.loop();
  EXPECT_FALSE(connected.get_state());
  EXPECT_TRUE(std::isnan(this->unit_.current_temperature));
  this->connect();
  this->expect_poll();
  EXPECT_TRUE(connected.get_state());
  this->unit_.advance(60000);
  this->expect_commands({});
}

TEST_F(MadokaReadback, MaintenanceFlagsAreIndependentAndExpire) {
  binary_sensor::BinarySensor cleaning;
  binary_sensor::BinarySensor replacement;
  this->unit_.enable_readings();
  this->unit_.set_filter_cleaning_binary_sensor(&cleaning);
  this->unit_.set_filter_replacement_binary_sensor(&replacement);
  this->connect();
  this->expect_poll();
  this->notify(0x0100, 0x62, 1);
  EXPECT_TRUE(cleaning.has_state());
  EXPECT_TRUE(cleaning.get_state());
  EXPECT_FALSE(replacement.get_state());
  this->notify(0x0100, 0x62, 16);
  EXPECT_FALSE(cleaning.get_state());
  EXPECT_TRUE(replacement.get_state());
  this->unit_.advance(90000);
  EXPECT_FALSE(cleaning.has_state());
  EXPECT_FALSE(replacement.has_state());
}

TEST_F(MadokaReadback, OnlyRequestedBackgroundGroupsArePolled) {
  sensor::Sensor level;
  binary_sensor::BinarySensor connected;
  this->unit_.enable_readings();
  this->unit_.set_controller_connected_binary_sensor(&connected);
  this->unit_.set_display_brightness_sensor(&level);
  this->connect();
  this->expect_poll();
  EXPECT_TRUE(connected.get_state());
  this->unit_.advance(1500);
  this->expect_commands({0x0302});
  this->notify(0x0302, 0x32, 19);
  EXPECT_EQ(level.get_state(), 19);
  esp_ble_gattc_cb_param_t event{};
  this->unit_.gattc_event_handler(ESP_GATTC_DISCONNECT_EVT, 0, &event);
  EXPECT_FALSE(connected.get_state());
  EXPECT_FALSE(level.has_state());
  this->unit_.advance(3600000);
  this->expect_commands({});
}

TEST(MadokaReadings, RejectsTruncatedAndUnknownData) {
  MadokaReadings readings;
  text_sensor::TextSensor profile;
  readings.set_temperature_profile_text_sensor(&profile);
  ASSERT_TRUE(readings.parse_readings(std::array<uint8_t, 13>{13, 0, 0, 0x40, 0x30, 1, 0, 0x31, 1, 2, 0x32, 1, 0}));
  EXPECT_EQ(profile.get_state(), "Independent");
  EXPECT_FALSE(readings.parse_readings(std::array<uint8_t, 7>{7, 0, 0, 0x40, 0x31, 2, 0}));
  EXPECT_EQ(profile.get_state(), "Independent");
  readings.clear_group(0x0040);
  EXPECT_FALSE(profile.has_state());
}

TEST(MadokaReadings, DistinguishesActiveAndStoredFaults) {
  MadokaReadings readings;
  text_sensor::TextSensor active;
  text_sensor::TextSensor history;
  readings.set_active_fault_text_sensor(&active);
  readings.set_last_fault_text_sensor(&history);
  std::array<uint8_t, 13> reply{13, 0, 1, 0, 0x50, 1, 1, 0x90, 4, 0, 'A', '1', 3};
  ASSERT_TRUE(readings.parse_readings(reply));
  EXPECT_EQ(active.get_state(), "A1-03");
  reply[6] = 0;
  ASSERT_TRUE(readings.parse_readings(reply));
  EXPECT_EQ(active.get_state(), "None");
  EXPECT_EQ(history.get_state(), "A1-03");
}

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

}  // namespace esphome::daikin_madoka::testing
#endif
