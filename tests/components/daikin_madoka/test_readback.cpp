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

TEST_F(MadokaReadback, ModeWriteKeepsTheSetpointExpiry) {
  this->unit_.enable_adaptive_setpoints();
  // Linked setpoint reply: cool 22, heat 21, limits 16 to 31 (heat) and 17 to 32 (cool)
  std::vector<uint8_t> reply{37,   0, 0x00, 0x40, 0x20, 2, 11, 0, 0x21, 2, 10, 128, 0x30, 1, 0,  0x31, 1, 0, 0x32, 1, 1,
                             0xA2, 2, 8,    128,  0xA3, 2, 8,  0, 0xB2, 2, 16, 0,   0xB3, 2, 15, 128};
  ASSERT_EQ(reply.size(), reply[0]);
  for (size_t pos = 0; pos < reply.size(); pos += 19) {
    std::vector<uint8_t> chunk{static_cast<uint8_t>(pos / 19)};
    chunk.insert(chunk.end(), reply.begin() + pos, reply.begin() + std::min(pos + 19, reply.size()));
    esp_ble_gattc_cb_param_t event{};
    event.notify = {1, chunk.data(), static_cast<uint16_t>(chunk.size())};
    this->unit_.gattc_event_handler(ESP_GATTC_NOTIFY_EVT, 0, &event);
  }
  ASSERT_FLOAT_EQ(this->unit_.target_temperature_low, 21);
  ASSERT_FLOAT_EQ(this->unit_.target_temperature_high, 22);

  // The unit stays silent after the mode write
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  this->unit_.advance(600);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETTING_STATUS});
  this->unit_.advance(400);
  this->expect_poll();
  this->unit_.advance(1800);
  this->expect_poll();  // Second status read about 2 s after the write

  // The reply arrived 2800 ms before this point
  this->unit_.advance(45000 - 2800 - 10);
  EXPECT_FLOAT_EQ(this->unit_.target_temperature_low, 21);
  this->unit_.advance(20);
  EXPECT_TRUE(std::isnan(this->unit_.target_temperature_low));
  EXPECT_TRUE(std::isnan(this->unit_.target_temperature_high));
  EXPECT_TRUE(this->client_.commands.empty());
}

}  // namespace esphome::daikin_madoka::testing
#endif
