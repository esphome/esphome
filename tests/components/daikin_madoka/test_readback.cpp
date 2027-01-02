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

// Exercise the real discovery timer and preferences without exiting the host test process.
struct DiscoveryApp {
  unsigned reboots{0};
  bool is_setup_complete() const { return true; }
  void safe_reboot() { ++this->reboots; }
};
static DiscoveryApp App;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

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

  // 0x0040 with limits 16 to 31 (heat) and 17 to 32 (cool).
  void setpoints(float heat, float cool, bool linked = false, uint8_t range = 0) {
    const auto low = decode_value<uint16_t>(static_cast<uint16_t>(heat * SETPOINT_SCALE));
    const auto high = decode_value<uint16_t>(static_cast<uint16_t>(cool * SETPOINT_SCALE));
    const uint8_t mode = linked ? 0 : 2;
    const uint8_t gap = linked ? 1 : 0;
    std::vector<uint8_t> reply{37, 0,     0x00, 0x40, 0x20, 2,    high[0], high[1], 0x21, 2,  low[0], low[1], 0x30,
                               1,  range, 0x31, 1,    mode, 0x32, 1,       gap,     0xA2, 2,  8,      128,    0xA3,
                               2,  8,     0,    0xB2, 2,    16,   0,       0xB3,    2,    15, 128};
    ASSERT_EQ(reply.size(), reply[0]);
    for (size_t pos = 0; pos < reply.size(); pos += 19) {
      std::vector<uint8_t> chunk{static_cast<uint8_t>(pos / 19)};
      chunk.insert(chunk.end(), reply.begin() + pos, reply.begin() + std::min(pos + 19, reply.size()));
      esp_ble_gattc_cb_param_t event{};
      event.notify = {1, chunk.data(), static_cast<uint16_t>(chunk.size())};
      this->unit_.gattc_event_handler(ESP_GATTC_NOTIFY_EVT, 0, &event);
    }
  }

  void reply_to_poll(bool power) {
    this->expect_poll();
    this->notify(CMD_GET_SETTING_STATUS, 0x20, power);
    this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);  // Madoka wire value for Heat
    this->notify(CMD_GET_SENSOR_INFORMATION, 0x40, 22);
  }
};

class TestTarget : public number::Number {
 public:
  explicit TestTarget(DaikinMadoka &unit) : unit_(unit) {}
  void control(float value) override { this->unit_.set_target(this, value); }

 protected:
  DaikinMadoka &unit_;
};

class MadokaTargets : public MadokaReadback {
 protected:
  TestTarget target_{this->unit_}, heat_{this->unit_}, cool_{this->unit_};

  void configure(bool independent = false, bool automatic = true) {
    // The host backend reads the previous run's file lazily on the first load.
    uint8_t ignored;
    global_preferences->load_from_key(0, &ignored, sizeof(ignored));
    ASSERT_TRUE(global_preferences->reset());
    App.reboots = 0;
    this->unit_.enable_adaptive_setpoints();
    if (automatic) {
      this->unit_.set_auto_target_number(&this->target_);
    }
    this->unit_.set_heat_target_number(&this->heat_);
    this->unit_.set_cool_target_number(&this->cool_);
    if (independent) {
      this->unit_.set_initial_independent();
    }
    this->unit_.setup();
  }
};

TEST_F(MadokaTargets, LinkedDiscoveryUsesTheBoundForTheCurrentMode) {
  this->configure();
  EXPECT_FALSE(this->unit_.traits().has_feature_flags(climate::CLIMATE_SUPPORTS_TWO_POINT_TARGET_TEMPERATURE));
  EXPECT_TRUE(this->heat_.is_internal());
  EXPECT_TRUE(this->cool_.is_internal());
  EXPECT_FALSE(this->target_.is_internal());
  this->setpoints(21, 22, true);
  EXPECT_FLOAT_EQ(this->target_.state, 22);
  this->notify(CMD_GET_SETTING_STATUS, 0x20, 1);
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);
  EXPECT_FLOAT_EQ(this->unit_.target_temperature, 21);
  EXPECT_FLOAT_EQ(this->target_.state, 21);
  this->heat_.make_call().set_value(24).perform();
  this->expect_commands({});
  this->target_.make_call().set_value(23).perform();
  this->expect_commands({CMD_SET_SETPOINT});
  EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x20, 2, 12, 0, 0x21, 2, 11, 128}));
  EXPECT_FLOAT_EQ(this->target_.state, 21);
  this->setpoints(23, 24, true);
  EXPECT_FLOAT_EQ(this->target_.state, 23);
}

TEST_F(MadokaTargets, InvalidSingleTargetCannotStartOrPreventOff) {
  this->configure();
  this->setpoints(21, 22, true);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature_low(20).perform();
  this->unit_.advance(250);
  this->expect_poll();
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).set_target_temperature(NAN).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  EXPECT_EQ(this->client_.last_power, (std::vector<uint8_t>{0x20, 1, 0}));
}

TEST_F(MadokaTargets, IndependentDiscoveryAcceptsOneEditAndExpiresBothNumbers) {
  this->configure(true);
  EXPECT_TRUE(this->unit_.traits().has_feature_flags(climate::CLIMATE_SUPPORTS_TWO_POINT_TARGET_TEMPERATURE));
  EXPECT_TRUE(this->target_.is_internal());
  EXPECT_FALSE(this->heat_.is_internal());
  EXPECT_FALSE(this->cool_.is_internal());
  this->setpoints(20, 24);
  EXPECT_FLOAT_EQ(this->heat_.state, 20);
  EXPECT_FLOAT_EQ(this->cool_.state, 24);
  this->cool_.make_call().set_value(25).perform();
  this->expect_commands({CMD_SET_SETPOINT});
  EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x20, 2, 12, 128}));
  this->unit_.advance(45000);
  EXPECT_FALSE(this->heat_.has_state());
  EXPECT_FALSE(this->cool_.has_state());
  EXPECT_EQ(App.reboots, 0u);
}

TEST_F(MadokaTargets, ThreeReportsAndGracePeriodPersistTheNewDiscovery) {
  this->configure();
  this->setpoints(21, 22, true);
  this->setpoints(20, 25);
  this->setpoints(20, 25);
  this->unit_.advance(2000);
  EXPECT_FALSE(this->target_.has_state());
  EXPECT_TRUE(std::isnan(this->unit_.target_temperature));
  EXPECT_EQ(App.reboots, 0u);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_target_temperature(22).perform();
  this->unit_.advance(250);
  this->expect_poll();
  this->setpoints(20, 25);
  this->unit_.advance(1999);
  EXPECT_EQ(App.reboots, 0u);
  this->unit_.advance(1);
  EXPECT_EQ(App.reboots, 1u);
  DaikinMadoka restored;
  TestTarget target(restored), heat(restored), cool(restored);
  restored.enable_adaptive_setpoints();
  restored.set_auto_target_number(&target);
  restored.set_heat_target_number(&heat);
  restored.set_cool_target_number(&cool);
  restored.setup();
  EXPECT_TRUE(target.is_internal());
  EXPECT_FALSE(heat.is_internal());
  EXPECT_FALSE(cool.is_internal());
}

TEST_F(MadokaTargets, TransientProfilesAndDisconnectCancelRediscovery) {
  this->configure(true);
  for (int i = 0; i < 3; ++i) {
    this->setpoints(21, 22, true);
  }
  this->setpoints(20, 25);
  this->unit_.advance(2000);
  EXPECT_EQ(App.reboots, 0u);
  for (int i = 0; i < 3; ++i) {
    this->setpoints(21, 22, true);
  }
  this->unit_.node_state = espbt::ClientState::IDLE;
  this->unit_.gattc_event_handler(ESP_GATTC_DISCONNECT_EVT, 0, nullptr);
  EXPECT_FALSE(this->unit_.has_timeout_in(2000));
  this->unit_.advance(2000);
  EXPECT_EQ(App.reboots, 0u);
}

TEST_F(MadokaTargets, SeparateControlsAloneNeverRediscover) {
  this->configure(false, false);
  for (int i = 0; i < 4; ++i) {
    this->setpoints(21, 22, true);
  }
  this->unit_.advance(2000);
  EXPECT_FLOAT_EQ(this->heat_.state, 21);
  EXPECT_FLOAT_EQ(this->cool_.state, 22);
  EXPECT_EQ(App.reboots, 0u);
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

TEST_F(MadokaReadback, AdaptiveHeatSetsTheTargetBeforePowerOn) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_target_temperature_low(22).perform();
  this->unit_.advance(1000);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETPOINT, CMD_SET_SETTING_STATUS});
  EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x21, 2, 11, 0}));
  EXPECT_EQ(this->client_.last_power, (std::vector<uint8_t>{0x20, 1, 1}));
}

TEST_F(MadokaReadback, InvalidHeatTargetBlocksStartButKeepsFanAndOff) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->unit_.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT)
      .set_target_temperature_low(32)  // Above this controller's heating limit
      .set_fan_mode(climate::CLIMATE_FAN_LOW)
      .perform();
  this->expect_commands({CMD_SET_FAN_SPEED});
  this->unit_.advance(450);
  this->expect_poll();
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).set_target_temperature_low(32).perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  EXPECT_EQ(this->client_.last_power, (std::vector<uint8_t>{0x20, 1, 0}));
  this->unit_.advance(450);
  this->expect_poll();
}

TEST_F(MadokaReadback, QueuedOffCannotRelaxHeatCoolOrderingBeforePowerDown) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->notify(CMD_GET_SETTING_STATUS, 0x20, 1);
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 2);
  ASSERT_EQ(this->unit_.mode, climate::CLIMATE_MODE_HEAT_COOL);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT_COOL).set_target_temperature_low(20).perform();
  this->expect_commands({CMD_SET_OPERATION_MODE});
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).set_target_temperature_low(25).perform();
  this->unit_.advance(1000);
  this->expect_commands({CMD_SET_SETPOINT, CMD_SET_SETTING_STATUS});
  EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x21, 2, 10, 0}));  // Keep the valid 20/24 pair.
  EXPECT_EQ(this->client_.last_power, (std::vector<uint8_t>{0x20, 1, 0}));
}

TEST_F(MadokaReadback, OffChecksAQueuedHeatCoolModeBeforeItReplacesHeat) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->notify(CMD_GET_SETTING_STATUS, 0x20, 1);
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);
  ASSERT_EQ(this->unit_.mode, climate::CLIMATE_MODE_HEAT);
  this->unit_.make_call().set_fan_mode(climate::CLIMATE_FAN_LOW).perform();
  this->expect_commands({CMD_SET_FAN_SPEED});
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT_COOL).set_target_temperature_low(20).perform();
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).set_target_temperature_low(25).perform();
  this->unit_.advance(1200);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETPOINT, CMD_SET_SETTING_STATUS});
  EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x21, 2, 10, 0}));
  EXPECT_EQ(this->client_.last_power, (std::vector<uint8_t>{0x20, 1, 0}));
}

TEST_F(MadokaReadback, UnsupportedCrossedEchoBlocksStartButKeepsFanAndOff) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(25, 20, false, 1);  // Additional range restrictions are unsupported.
  ASSERT_FLOAT_EQ(this->unit_.target_temperature_low, 25);
  ASSERT_FLOAT_EQ(this->unit_.target_temperature_high, 20);
  for (auto mode : {climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_COOL}) {
    this->unit_.make_call()
        .set_mode(mode)
        .set_target_temperature_low(25)
        .set_target_temperature_high(20)
        .set_fan_mode(climate::CLIMATE_FAN_LOW)
        .perform();
    this->expect_commands({CMD_SET_FAN_SPEED});
    this->unit_.advance(450);
    this->expect_poll();
  }
  this->unit_.make_call()
      .set_mode(climate::CLIMATE_MODE_OFF)
      .set_target_temperature_low(25)
      .set_target_temperature_high(20)
      .perform();
  this->expect_commands({CMD_SET_SETTING_STATUS});
  EXPECT_EQ(this->client_.last_power, (std::vector<uint8_t>{0x20, 1, 0}));
}

TEST_F(MadokaReadback, NewFractionalTargetCannotStartOrRoundSilently) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->unit_.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT)
      .set_target_temperature_low((72.0f - 32.0f) / 1.8f)
      .perform();
  this->unit_.advance(250);
  this->expect_poll();
}

TEST_F(MadokaReadback, StaleTargetsCannotAllowACrossedHeatCoolStart) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 20);
  this->unit_.make_call().set_target_temperature_low(25).perform();
  this->expect_commands({CMD_SET_SETPOINT});
  this->unit_.advance(650);
  this->expect_poll();
  this->setpoints(19, 20);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT_COOL).perform();
  this->unit_.advance(250);
  this->expect_poll();  // Effective targets are still 25/20
  this->unit_.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature_low(19)
      .set_target_temperature_high(20)
      .perform();
  this->unit_.advance(250);
  this->expect_poll();  // Echoing the old pair must not overwrite the pending change.
  this->setpoints(25, 20);
  this->setpoints(19, 20);  // After confirmation a wall edit takes effect immediately.
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT_COOL).perform();
  this->expect_commands({CMD_SET_OPERATION_MODE});
}

TEST_F(MadokaReadback, UnconfirmedTargetsExpireIndependently) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(22, 20);
  this->unit_.make_call().set_target_temperature_low(25).perform();
  this->expect_commands({CMD_SET_SETPOINT});
  this->unit_.advance(1000);
  this->expect_poll();
  this->unit_.make_call().set_target_temperature_high(24).perform();
  this->expect_commands({CMD_SET_SETPOINT});
  this->unit_.advance(3999);
  this->expect_poll();
  this->setpoints(22, 20);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT_COOL).perform();
  this->unit_.advance(250);
  this->expect_poll();  // 25/24 was crossed when requested.
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT_COOL).perform();
  this->expect_commands({CMD_SET_OPERATION_MODE});  // Only heating expired, leaving 22/24.
}

TEST_F(MadokaReadback, StaleModeCannotAllowACrossedEditAfterHeatCoolStart) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 20);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT_COOL).perform();
  this->unit_.advance(600);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETTING_STATUS});
  this->unit_.advance(450);
  this->expect_poll();
  this->notify(CMD_GET_SETTING_STATUS, 0x20, 1);
  this->notify(CMD_GET_OPERATION_MODE, 0x20, 4);  // Still reports Heat
  this->unit_.make_call().set_target_temperature_low(25).perform();
  this->unit_.advance(250);
  this->expect_poll();
  this->unit_.advance(3700);  // Five seconds from the mode write, including the follow-up poll
  this->expect_poll();
  this->unit_.make_call().set_target_temperature_low(25).perform();
  this->expect_commands({CMD_SET_SETPOINT});  // Back to the reported Heat mode.
}

TEST_F(MadokaReadback, FractionalEchoPreservesQueuedAndSubmittedHeatEdits) {
  this->unit_.enable_adaptive_setpoints();
  for (bool submitted : {false, true}) {
    SCOPED_TRACE(submitted);
    this->setpoints(21.5f, 24.5f);
    this->unit_.make_call().set_fan_mode(climate::CLIMATE_FAN_LOW).perform();
    this->expect_commands({CMD_SET_FAN_SPEED});
    this->unit_.make_call().set_target_temperature_low(22).perform();
    if (submitted) {
      this->unit_.advance(200);
      this->expect_commands({CMD_SET_SETPOINT});
      EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x21, 2, 11, 0}));
    }
    this->unit_.make_call().set_target_temperature_low(21.5f).set_target_temperature_high(25).perform();
    this->unit_.advance(submitted ? 400 : 200);
    this->expect_commands({CMD_SET_SETPOINT});
    if (submitted) {
      EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x20, 2, 12, 128}));
    } else {
      EXPECT_EQ(this->client_.last_setpoint, (std::vector<uint8_t>{0x21, 2, 11, 0, 0x20, 2, 12, 128}));
    }
    this->unit_.advance(650);
    this->expect_poll();
    this->setpoints(22, 25);
  }
}

TEST_F(MadokaReadback, FractionalEchoDoesNotBlockHeatWhileAWholeTargetIsPending) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(21.5f, 24.5f);
  this->unit_.make_call().set_target_temperature_low(22).perform();
  this->expect_commands({CMD_SET_SETPOINT});
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_target_temperature_low(21.5f).perform();
  this->unit_.advance(1000);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETTING_STATUS});
}

TEST_F(MadokaReadback, ProfileChangeCancelsRepeatedStartAfterTargetWrite) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_target_temperature_low(22).perform();
  this->unit_.advance(600);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETPOINT});
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  this->setpoints(21, 22, true);
  this->unit_.advance(1450);
  EXPECT_TRUE(this->client_.last_power.empty());
}

TEST_F(MadokaReadback, ANewIndependentStartDoesNotInheritAnEarlierTarget) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->unit_.make_call().set_target_temperature_low(22).perform();
  this->expect_commands({CMD_SET_SETPOINT});
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  this->setpoints(21, 22, true);
  this->unit_.advance(1000);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETTING_STATUS});
}

TEST_F(MadokaReadback, ProfileChangeKeepsOffAfterTargetWrite) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(19, 24);
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_target_temperature_low(22).perform();
  this->unit_.advance(600);
  this->expect_commands({CMD_SET_OPERATION_MODE, CMD_SET_SETPOINT});
  this->unit_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  this->setpoints(21, 22, true);
  this->unit_.advance(400);
  this->expect_commands({CMD_SET_SETTING_STATUS});
  EXPECT_EQ(this->client_.last_power, (std::vector<uint8_t>{0x20, 1, 0}));
}

TEST_F(MadokaReadback, ModeWriteKeepsTheSetpointExpiry) {
  this->unit_.enable_adaptive_setpoints();
  this->setpoints(21, 22, true);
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
