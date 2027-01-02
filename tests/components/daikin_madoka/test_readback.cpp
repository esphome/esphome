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
#define USE_DAIKIN_MADOKA_CONTROLS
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

  void fan_reply(uint8_t cool, uint8_t heat) {
    std::array<uint8_t, 11> chunk{0, 10, 0, 0, 0x50, 0x20, 1, cool, 0x21, 1, heat};
    esp_ble_gattc_cb_param_t event{};
    event.notify = {1, chunk.data(), chunk.size()};
    this->unit_.gattc_event_handler(ESP_GATTC_NOTIFY_EVT, 0, &event);
  }

  void fan_poll(uint8_t cool, uint8_t heat) {
    this->unit_.update();
    this->unit_.advance(300);
    this->expect_poll();
    this->fan_reply(cool, heat);
  }

  void reply_to_poll(bool power) {
    this->expect_poll();
    this->notify(CMD_GET_SETTING_STATUS, 0x20, power);
    this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);  // Madoka wire value for Heat
    this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 22);
  }
};

TEST_F(MadokaReadback, DismissRequiresOnlyCleaningAndNeverSendsTheTimerField) {
  this->unit_.enable_filter_readback();
  this->unit_.dismiss_filter();
  this->notify(CMD_MAINTENANCE, 0x62, 17);
  this->unit_.dismiss_filter();
  this->expect_commands({});
  this->notify(CMD_MAINTENANCE, 0x62, 1);
  this->unit_.dismiss_filter();
  this->unit_.reset_filter();
  this->expect_commands({CMD_RESET_FILTER});
  EXPECT_EQ(this->unit_.reset_submissions(), 1);
  this->notify(CMD_RESET_FILTER, 0x51, 1);
  this->notify(CMD_RESET_FILTER, 0x51, 1);
  EXPECT_EQ(this->unit_.reset_replies(), 1);
  EXPECT_EQ(this->client_.payloads.back(), (std::vector<uint8_t>{0x51, 1, 1}));
  this->unit_.advance(1200);
  this->expect_commands({CMD_MAINTENANCE});
  this->unit_.advance(200);
  this->unit_.reset_filter();
  this->expect_commands({});
}

TEST_F(MadokaReadback, ExpiredOrChangedFlagsBlockDismissal) {
  this->unit_.enable_filter_readback();
  this->notify(CMD_MAINTENANCE, 0x62, 1);
  this->unit_.update();
  this->unit_.dismiss_filter();
  this->notify(CMD_MAINTENANCE, 0x62, 0x10);
  this->unit_.advance(600);
  this->expect_poll();
  this->notify(CMD_MAINTENANCE, 0x62, 1);
  this->unit_.advance(91000);
  this->client_.commands.clear();
  this->unit_.dismiss_filter();
  this->expect_commands({});
}

TEST_F(MadokaReadback, CombinedResetIsExplicitAndSubmittedOnlyOnce) {
  this->unit_.reset_filter();
  this->expect_commands({CMD_RESET_FILTER});
  EXPECT_EQ(this->client_.payloads.back(), (std::vector<uint8_t>{0x51, 1, 1, 0xFE, 1, 1}));
  this->unit_.advance(31000);
  this->expect_commands({CMD_MAINTENANCE});
  const auto submissions = this->client_.submissions;
  this->client_.accept = false;
  this->unit_.reset_filter();
  this->unit_.advance(30000);
  EXPECT_EQ(this->client_.submissions, submissions + 1);
}

TEST_F(MadokaReadback, DisplayConfirmationNeedsAReadAfterTheWrite) {
  text_sensor::TextSensor status;
  number::ApplyNumber<[](number::Number *, float) {}> level;
  this->unit_.set_command_status_text_sensor(&status);
  this->unit_.set_screen_brightness_number(&level);
  this->unit_.set_display_level(0x32, 20);
  this->expect_commands({});
  this->unit_.set_display_level(0x32, 15);
  this->expect_commands({CMD_SET_DISPLAY});
  EXPECT_FALSE(level.has_state());
  EXPECT_EQ(status.get_state(), "Pending (Display)");
  this->notify(CMD_DISPLAY, 0x32, 15);
  EXPECT_EQ(status.get_state(), "Pending (Display)");
  this->unit_.advance(600);
  this->expect_commands({CMD_DISPLAY});
  this->notify(CMD_DISPLAY, 0x32, 14);
  EXPECT_EQ(level.state, 14);
  EXPECT_EQ(status.get_state(), "Pending (Display)");
  this->notify(CMD_DISPLAY, 0x32, 15);
  EXPECT_EQ(level.state, 15);
  EXPECT_EQ(status.get_state(), "Confirmed (Display)");
}

TEST_F(MadokaReadback, ManualFanWritesAndConfirmationUseBothChannels) {
  text_sensor::TextSensor status;
  this->unit_.set_command_status_text_sensor(&status);
  this->unit_.set_fan_channel(2);
  this->expect_commands({CMD_SET_FAN_SPEED});
  EXPECT_EQ(this->client_.payloads.back(), (std::vector<uint8_t>{0x20, 1, 3, 0x21, 1, 3}));
  this->unit_.advance(500);
  this->expect_poll();
  this->fan_reply(3, 1);
  EXPECT_EQ(status.get_state(), "Pending (Fan)");
  this->fan_reply(3, 3);
  EXPECT_EQ(status.get_state(), "Confirmed (Fan)");
}

TEST_F(MadokaReadback, AutomaticSynchronizationRequiresOptInAndTwoDifferentPolls) {
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);
  this->fan_poll(1, 5);
  this->fan_poll(1, 5);
  this->unit_.advance(1000);
  this->expect_commands({});
  this->unit_.enable_fan_sync();
  this->fan_poll(1, 5);
  this->fan_reply(1, 5);
  this->unit_.advance(1000);
  this->expect_commands({});
  this->fan_poll(1, 5);
  this->unit_.advance(499);
  this->expect_commands({});
  this->unit_.advance(1);
  this->expect_commands({CMD_SET_FAN_SPEED});
  EXPECT_EQ(this->client_.payloads.back(), (std::vector<uint8_t>{0x20, 1, 5, 0x21, 1, 5}));
}

TEST_F(MadokaReadback, DisconnectCancelsFanCorrectionAndClearsMaintenanceFlags) {
  this->unit_.enable_fan_sync();
  this->unit_.enable_filter_readback();
  this->notify(CMD_MAINTENANCE, 0x62, 1);
  this->fan_poll(1, 1);
  this->fan_poll(1, 5);
  this->fan_poll(1, 5);
  esp_ble_gattc_cb_param_t event{};
  this->unit_.gattc_event_handler(ESP_GATTC_DISCONNECT_EVT, 0, &event);
  this->unit_.advance(1000);
  this->expect_commands({});
  this->connect();
  this->expect_poll();
  this->unit_.dismiss_filter();
  this->expect_commands({});
}

TEST_F(MadokaReadback, ReauthenticationCannotReuseCleaningState) {
  this->unit_.enable_filter_readback();
  this->notify(CMD_MAINTENANCE, 0x62, 1);
  this->connect();
  this->expect_poll();
  this->unit_.dismiss_filter();
  this->expect_commands({});
}

TEST_F(MadokaReadback, OfflineTemperatureRequestsReportRejection) {
  text_sensor::TextSensor status;
  this->unit_.set_command_status_text_sensor(&status);
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->unit_.make_call().set_target_temperature_low(20).set_target_temperature_high(24).perform();
  EXPECT_EQ(status.get_state(), "Rejected (Temperature)");
  this->expect_commands({});
}

TEST_F(MadokaReadback, PersistentFanMismatchAllowsOnlyOneDelayedRetry) {
  this->unit_.enable_fan_sync();
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 3);
  const auto mismatch = [this]() {
    this->fan_poll(1, 5);
    this->fan_poll(1, 5);
    this->unit_.advance(500);
  };
  mismatch();
  this->expect_commands({CMD_SET_FAN_SPEED});
  this->unit_.advance(10000);
  this->client_.commands.clear();
  mismatch();
  this->expect_commands({});
  this->unit_.advance(50000);
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 3);
  mismatch();
  this->expect_commands({CMD_SET_FAN_SPEED});
  this->unit_.advance(70000);
  this->client_.commands.clear();
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 3);
  mismatch();
  this->expect_commands({});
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
