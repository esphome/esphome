#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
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

  void authenticate() {
    esp_ble_gap_cb_param_t auth{};
    auth.ble_security.auth_cmpl.success = true;
    this->unit_.gap_event_handler(ESP_GAP_BLE_AUTH_CMPL_EVT, &auth);
  }

  void connect() {
    this->client_.disconnected = false;
    this->client_.services_released = false;
    this->authenticate();
    esp_ble_gattc_cb_param_t reg{};
    reg.reg_for_notify.handle = 1;
    this->unit_.gattc_event_handler(ESP_GATTC_REG_FOR_NOTIFY_EVT, 0, &reg);
    this->client_.services_released = true;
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

TEST_F(MadokaReadback, DisconnectOrCloseCancelsTheReadAcrossReconnection) {
  for (auto event : {ESP_GATTC_DISCONNECT_EVT, ESP_GATTC_CLOSE_EVT}) {
    SCOPED_TRACE(event);
    this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
    this->expect_commands({CMD_SET_SETTING_STATUS});
    this->unit_.advance(1000);
    this->expect_poll();
    this->unit_.node_state = espbt::ClientState::IDLE;
    this->unit_.gattc_event_handler(event, 0, nullptr);
    EXPECT_FALSE(this->unit_.has_timeout_in(1000));
    this->connect();
    this->unit_.advance(10000);
    this->expect_poll();  // Registration only
  }
}

TEST_F(MadokaReadback, IdleWithoutAGattEventClearsTemperaturesOnce) {
  this->unit_.current_temperature = 22;
  this->unit_.target_temperature_low = 19;
  this->unit_.target_temperature_high = 24;
  unsigned publications = 0;
  this->unit_.add_on_state_callback([&](climate::Climate &state) {
    publications++;
    EXPECT_TRUE(std::isnan(state.current_temperature));
    EXPECT_TRUE(std::isnan(state.target_temperature_low));
    EXPECT_TRUE(std::isnan(state.target_temperature_high));
  });
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->unit_.loop();
  this->unit_.loop();
  EXPECT_EQ(publications, 1u);
  this->expect_commands({});
}

TEST_F(MadokaReadback, BluetoothShutdownCancelsTheReadWhileTheQueueIsIdle) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  this->unit_.advance(1000);
  this->expect_poll();
  ASSERT_TRUE(this->unit_.has_timeout_in(1000));
  this->unit_.ble_before_disabled_event_handler();
  EXPECT_FALSE(this->unit_.has_timeout_in(1000));
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  this->expect_commands({});
  this->connect();
  this->unit_.advance(10000);
  this->expect_poll();  // Registration only
}

TEST_F(MadokaReadback, ReauthenticationDropsQueuedPowerAndThePendingModeRead) {
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  this->expect_commands({CMD_SET_OPERATION_MODE});
  this->unit_.advance(100);  // Reauthenticate during the 600 ms mode cooldown, without a disconnect event.
  this->authenticate();
  ASSERT_TRUE(this->client_.connected());
  EXPECT_EQ(this->client_.registrations, 1u);
  this->unit_.advance(10000);
  this->expect_poll();  // A fresh poll using the existing handles
  this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 22);
  EXPECT_EQ(this->unit_.current_temperature, 22.0f);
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
