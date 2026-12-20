#pragma once

#ifdef USE_ESP32

#include <array>
#include <span>

#include <esp_gattc_api.h>

#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "daikin_madoka_protocol.h"
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
#include "daikin_madoka_setpoint.h"
#endif

#ifdef USE_DAIKIN_MADOKA_EXTENDED
#include "daikin_madoka_readings.h"
#include "esphome/components/button/button.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/core/preferences.h"
#include <string>
#endif

namespace esphome::daikin_madoka {

namespace espbt = esphome::esp32_ble_tracker;

#ifdef USE_DAIKIN_MADOKA_EXTENDED
// Five poll reads, four climate writes, three independent display fields and one filter reset.
static constexpr uint8_t QUERY_QUEUE_SIZE = 13;
#else
// Deepest backlog is one poll (5) plus each SET command once (4): a command queued again replaces
// its queued entry, and the readback poll is only queued once the queue has drained
static constexpr uint8_t QUERY_QUEUE_SIZE = 9;
#endif

static constexpr uint16_t CMD_GET_SETTING_STATUS = 0x0020;
static constexpr uint16_t CMD_SET_SETTING_STATUS = 0x4020;
static constexpr uint16_t CMD_GET_OPERATION_MODE = 0x0030;
static constexpr uint16_t CMD_SET_OPERATION_MODE = 0x4030;
static constexpr uint16_t CMD_GET_SETPOINT = 0x0040;
static constexpr uint16_t CMD_SET_SETPOINT = 0x4040;
static constexpr uint16_t CMD_GET_FAN_SPEED = 0x0050;
static constexpr uint16_t CMD_SET_FAN_SPEED = 0x4050;
static constexpr uint16_t CMD_GET_SENSOR_INFORMATION = 0x0110;
static constexpr uint16_t CMD_SET_DISPLAY = 0x4302;
static constexpr uint16_t CMD_RESET_FILTER = 0x4220;
static constexpr uint16_t CMD_SET_FLAG = 0x4000;

static constexpr std::array<uint16_t, 5> POLL_CMDS{CMD_GET_SETTING_STATUS, CMD_GET_OPERATION_MODE, CMD_GET_SETPOINT,
                                                   CMD_GET_FAN_SPEED, CMD_GET_SENSOR_INFORMATION};
static constexpr std::array<uint8_t, 2> NO_ARGS{0x00, 0x00};

// BLE service and characteristic UUIDs
static const espbt::ESPBTUUID MADOKA_SERVICE_UUID = espbt::ESPBTUUID::from_raw("2141e110-213a-11e6-b67b-9e71128cae77");
static const espbt::ESPBTUUID NOTIFY_CHARACTERISTIC_UUID =
    espbt::ESPBTUUID::from_raw("2141e111-213a-11e6-b67b-9e71128cae77");
static const espbt::ESPBTUUID WWR_CHARACTERISTIC_UUID =
    espbt::ESPBTUUID::from_raw("2141e112-213a-11e6-b67b-9e71128cae77");

struct Query {
  uint16_t cmd;
  QueryArgs args;
  bool requires_profile{false};
  uint8_t failures{0};
};

class DaikinMadoka final : public climate::Climate,
                           public esphome::ble_client::BLEClientNode,
                           public PollingComponent
#ifdef USE_DAIKIN_MADOKA_EXTENDED
    ,
                           public MadokaReadings
#endif
{
 public:
#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
  void enable_adaptive_setpoints() { this->adaptive_setpoints_ = true; }
#endif
#ifdef USE_DAIKIN_MADOKA_EXTENDED
  SUB_BINARY_SENSOR(controller_connected)
  SUB_TEXT_SENSOR(command_status)
  void setup() override;
  SUB_NUMBER(screen_contrast)
  SUB_NUMBER(screen_brightness)
  SUB_NUMBER(led_ring)
  SUB_TEXT_SENSOR(temperature_profile)
  SUB_NUMBER(auto_target)
  SUB_NUMBER(heat_target)
  SUB_NUMBER(cool_target)
  void set_initial_independent(bool independent) { this->initial_independent_ = independent; }
  SUB_SENSOR(indoor_hours)
  SUB_SENSOR(fan_hours)
  SUB_SENSOR(power_hours)
  void set_target(uint8_t tag, float value);
  SUB_SELECT(heating_speed)
  SUB_SELECT(cooling_speed)
  void set_display_level(uint8_t tag, float value);
  void set_fan_channel(uint8_t tag, size_t index);
  void reset_filter();
  uint32_t reset_submissions() const { return this->reset_submissions_; }
  uint32_t reset_replies() const { return this->reset_replies_; }

  void enable_readings() { this->readings_enabled_ = true; }
  bool begin_diagnostics(const std::string &section);
  std::string end_diagnostics();
#endif
  void update() override;
  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;
  void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) override;
  void dump_config() override;
  climate::ClimateTraits traits() override {
    auto traits = climate::ClimateTraits();
    traits.set_supported_modes({
        climate::CLIMATE_MODE_OFF,
        climate::CLIMATE_MODE_HEAT_COOL,
        climate::CLIMATE_MODE_COOL,
        climate::CLIMATE_MODE_HEAT,
        climate::CLIMATE_MODE_FAN_ONLY,
        climate::CLIMATE_MODE_DRY,
    });
    traits.set_supported_fan_modes({
        climate::CLIMATE_FAN_LOW,
        climate::CLIMATE_FAN_MEDIUM,
        climate::CLIMATE_FAN_HIGH,
        climate::CLIMATE_FAN_AUTO,
    });
    traits.set_visual_min_temperature(MIN_TEMP);
    traits.set_visual_max_temperature(MAX_TEMP);
    traits.set_visual_temperature_step(1);
    // Home Assistant maps a single Heat or Cool request to its own bound
    // when the device supports a range without requiring both values.
    traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
    if (!this->single_target_) {
      traits.add_feature_flags(climate::CLIMATE_SUPPORTS_TWO_POINT_TARGET_TEMPERATURE);
    }
    if (!this->adaptive_setpoints_) {
      traits.add_feature_flags(climate::CLIMATE_REQUIRES_TWO_POINT_TARGET_TEMPERATURE);
    }
    return traits;
  }

 protected:
  void control(const climate::ClimateCall &call) override;

  void enqueue_query_(uint16_t cmd, std::span<const uint8_t> args, bool requires_profile = false);
  void send_next_query_();
  bool write_query_(const Query &query);
  void process_incoming_chunk_(std::span<const uint8_t> chunk);
  void parse_cb_(std::span<const uint8_t> msg);
  void update_mode_from_status_();
  void fail_connection_(const LogString *reason);

#ifdef USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS
  void set_profile_(const SetpointConfig &profile);
  void clear_setpoints_();
  float heat_{NAN}, cool_{NAN};
  void refresh_climate_targets_();
  void reject_temperature_();
  SetpointConfig setpoints_{};
  bool adaptive_setpoints_{false};
  static constexpr uint32_t SETPOINT_TIMEOUT_ID = 9;
#else
  static constexpr bool adaptive_setpoints_ = false;
#endif

  void check_link_();
  void clear_link_state_();
  void fail_command_(uint16_t cmd);
  bool link_active_{false};
  bool power_known_{false};
  static constexpr uint32_t POST_MODE_READ_TIMEOUT_ID = 2;
#ifdef USE_DAIKIN_MADOKA_EXTENDED
  void on_control_sent_(uint16_t cmd);
  // Power, mode, temperatures, fan and three display fields may all be outstanding.
  struct PendingCommand {
    uint16_t cmd{0};
    QueryArgs args;
    bool sent{false};
    bool read_started{false};
  };
  std::array<PendingCommand, 7> pending_commands_{};
  const char *command_type_{nullptr};
  uint8_t verification_round_{0};
  void publish_command_(const char *state);
  void track_command_(uint16_t cmd, std::span<const uint8_t> args);
  void sent_command_(const Query &query);
  void clear_commands_();
  void check_command_(std::span<const uint8_t> msg);
  void verify_commands_();
  void expire_climate_(uint16_t cmd);
  bool initial_independent_{false};
  bool single_target_{false};
  ESPPreferenceObject layout_pref_{};
  uint8_t layout_confirmations_{0};
  bool layout_matches_() const;
  void observe_layout_();
  void sync_targets_();
  void sync_controls_(uint16_t cmd);
  bool reset_pending_{false};
  bool reset_lock_{false};
  uint32_t reset_submissions_{0};
  uint32_t reset_replies_{0};
  bool readings_enabled_{false};
  sensor::Sensor *hour_sensor_(uint8_t index);
  void schedule_hour_(uint8_t index, uint32_t delay_ms, uint8_t attempt);
  void receive_hours_(std::span<const uint8_t> msg);
  void stop_hours_();
  void start_readings_();
  void stop_readings_();
  void schedule_read_(uint16_t cmd, uint32_t delay_ms);
  void receive_readings_(std::span<const uint8_t> msg);

  // A diagnostic request has exclusive use of this small response buffer for two seconds.
  bool reading_diagnostics_{false};
  bool diagnostics_interrupted_{false};
  uint16_t diagnostic_cmd_{0};
  uint8_t diagnostic_energy_tag_{0};
  std::string diagnostic_result_;
  void collect_diagnostics_(std::span<const uint8_t> msg);
  static constexpr uint32_t DISPLAY_READ_ID = 3;
  static constexpr uint32_t FILTER_READ_ID = 4;
  static constexpr uint32_t RESET_LOCK_ID = 5;
  static constexpr uint32_t RESET_ARM_ID = 6;
  static constexpr uint32_t COMMAND_READ_ID = 7;
  static constexpr uint32_t LAYOUT_TIMEOUT_ID = 8;
#else
  static constexpr bool single_target_ = false;
#endif

  StaticRingBuffer<Query, QUERY_QUEUE_SIZE> query_queue_;
  MessageAssembler assembler_;
  uint16_t notify_handle_{0};
  uint16_t wwr_handle_{0};
  uint8_t device_mode_{0xFF};
  bool power_on_{false};
  // True while the query timeout is armed to pace the next send
  bool query_cooldown_{false};
  // A poll waits for the queue to drain, so it runs after any SET command ahead of it
  bool poll_pending_{false};
  // The last command written was a GET, so its reply may still be arriving
  bool get_in_flight_{false};

  static constexpr uint32_t QUERY_TIMEOUT_ID = 0;
  static constexpr uint32_t PUBLISH_TIMEOUT_ID = 1;
};

#ifdef USE_DAIKIN_MADOKA_EXTENDED
class MadokaTarget final : public number::Number {
 public:
  MadokaTarget(DaikinMadoka *parent, uint8_t tag) : parent_(parent), tag_(tag) {}

 protected:
  void control(float value) override { this->parent_->set_target(this->tag_, value); }
  DaikinMadoka *parent_;
  uint8_t tag_;
};

class MadokaDisplayLevel final : public number::Number {
 public:
  MadokaDisplayLevel(DaikinMadoka *parent, uint8_t tag) : parent_(parent), tag_(tag) {}

 protected:
  void control(float value) override { this->parent_->set_display_level(this->tag_, value); }
  DaikinMadoka *parent_;
  uint8_t tag_;
};

class MadokaFanSpeed final : public select::Select {
 public:
  MadokaFanSpeed(DaikinMadoka *parent, uint8_t tag) : parent_(parent), tag_(tag) {}

 protected:
  void control(size_t index) override { this->parent_->set_fan_channel(this->tag_, index); }
  DaikinMadoka *parent_;
  uint8_t tag_;
};

class MadokaFilterReset final : public button::Button {
 public:
  explicit MadokaFilterReset(DaikinMadoka *parent) : parent_(parent) {}

 protected:
  void press_action() override { this->parent_->reset_filter(); }
  DaikinMadoka *parent_;
};
#endif

}  // namespace esphome::daikin_madoka

#endif
