#pragma once

#ifdef USE_ESP32

#include <array>
#include <span>

#include <esp_gattc_api.h>

#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#ifdef USE_DAIKIN_MADOKA_CONTROLS
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "daikin_madoka_protocol.h"

namespace esphome::daikin_madoka {

namespace espbt = esphome::esp32_ble_tracker;

#ifdef USE_DAIKIN_MADOKA_CONTROLS
// One poll, four climate writes, three display fields, one filter action and two readbacks.
static constexpr uint8_t QUERY_QUEUE_SIZE = 15;
#else
// Deepest backlog is one poll (5) plus each SET command once (4): a command queued again replaces
// its queued entry, and the readback poll is only queued once the queue has drained
static constexpr uint8_t QUERY_QUEUE_SIZE = 9;
#endif

// BLE service and characteristic UUIDs
static const espbt::ESPBTUUID MADOKA_SERVICE_UUID = espbt::ESPBTUUID::from_raw("2141e110-213a-11e6-b67b-9e71128cae77");
static const espbt::ESPBTUUID NOTIFY_CHARACTERISTIC_UUID =
    espbt::ESPBTUUID::from_raw("2141e111-213a-11e6-b67b-9e71128cae77");
static const espbt::ESPBTUUID WWR_CHARACTERISTIC_UUID =
    espbt::ESPBTUUID::from_raw("2141e112-213a-11e6-b67b-9e71128cae77");

struct Query {
  uint16_t cmd;
  QueryArgs args;
};

class DaikinMadoka final : public climate::Climate, public esphome::ble_client::BLEClientNode, public PollingComponent {
 public:
#ifdef USE_DAIKIN_MADOKA_CONTROLS
  SUB_NUMBER(screen_contrast)
  SUB_NUMBER(screen_brightness)
  SUB_NUMBER(led_ring)
  SUB_SELECT(heating_speed)
  SUB_SELECT(cooling_speed)
  SUB_TEXT_SENSOR(command_status)
  void set_display_level(uint8_t tag, float value);
  void set_fan_channel(size_t index);
  void enable_fan_sync() { this->sync_fan_speeds_ = true; }
  void enable_filter_readback() { this->read_filter_ = true; }
  uint32_t reset_submissions() const { return this->reset_submissions_; }
  uint32_t reset_replies() const { return this->reset_replies_; }
  void reset_filter() { this->send_filter_action_(true); }
  void dismiss_filter() { this->send_filter_action_(false); }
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
    // control() only takes the low/high pair, so a single setpoint must not be offered in HEAT or COOL
    traits.add_feature_flags(climate::CLIMATE_SUPPORTS_TWO_POINT_TARGET_TEMPERATURE |
                             climate::CLIMATE_REQUIRES_TWO_POINT_TARGET_TEMPERATURE |
                             climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
    return traits;
  }

 protected:
  void control(const climate::ClimateCall &call) override;

  void enqueue_query_(uint16_t cmd, std::span<const uint8_t> args);
  void send_next_query_();
  bool write_query_(const Query &query);
  void process_incoming_chunk_(std::span<const uint8_t> chunk);
  void parse_cb_(std::span<const uint8_t> msg);
  void update_mode_from_status_();
  void fail_connection_(const LogString *reason);

#ifdef USE_DAIKIN_MADOKA_CONTROLS
  static constexpr uint8_t UNKNOWN_STATUS = 0xFF;
  static constexpr uint32_t DISPLAY_READ_ID = 0x50000;
  static constexpr uint32_t FILTER_READ_ID = 0x50001;
  static constexpr uint32_t RESET_LOCK_ID = 0x50002;
  static constexpr uint32_t RESET_ARM_ID = 0x50003;
  static constexpr uint32_t COMMAND_READ_ID = 0x50004;
  static constexpr uint32_t FAN_SYNC_ID = 0x50005;
  static constexpr uint32_t FAN_RETRY_ID = 0x50006;
  static constexpr uint32_t FILTER_EXPIRE_ID = 0x50007;
  static constexpr uint32_t DISPLAY_EXPIRE_ID = 0x50008;
  static constexpr uint32_t FAN_EXPIRE_ID = 0x50009;
  static constexpr uint32_t DISPLAY_VERIFY_ID = 0x5000A;
  static constexpr uint32_t FILTER_VERIFY_ID = 0x5000B;
  bool controls_online_() const {
    return this->node_state == espbt::ClientState::ESTABLISHED && this->wwr_handle_ && this->parent_->connected();
  }
  void schedule_control_read_(uint16_t cmd, uint32_t delay_ms, bool verify = false);
  void receive_controls_(std::span<const uint8_t> msg);
  void clear_controls_();
  void send_filter_action_(bool include_timer);
  bool read_filter_{false};
  bool cleaning_only_{false};
  bool reset_pending_{false};
  bool reset_lock_{false};
  bool filter_reply_pending_{false};
  uint32_t reset_submissions_{0};
  uint32_t reset_replies_{0};
  bool automatic_write_{false};
  bool mode_known_{false};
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
  void observe_fan_speeds_(std::span<const uint8_t> msg);
  void cancel_fan_sync_();
  bool sync_fan_speeds_{false};
  bool fan_read_pending_{false};
  uint8_t shared_speed_{UNKNOWN_STATUS};
  uint8_t requested_speed_{UNKNOWN_STATUS};
  uint8_t candidate_speed_{UNKNOWN_STATUS};
  uint8_t candidate_pair_{UNKNOWN_STATUS};
  uint8_t attempted_pair_{UNKNOWN_STATUS};
  bool fan_retry_ready_{false};
#endif

  StaticRingBuffer<Query, QUERY_QUEUE_SIZE> query_queue_;
  MessageAssembler assembler_;
  uint16_t notify_handle_{0};
  uint16_t wwr_handle_{0};
  uint8_t device_mode_{0};
  bool power_on_{false};
  // True while the query timeout is armed to pace the next send
  bool query_cooldown_{false};
  // A poll waits for the queue to drain, so it runs after any SET command ahead of it
  bool poll_pending_{false};
  // The last command written was a GET, so its reply may still be arriving
  bool get_in_flight_{false};

  static constexpr uint32_t QUERY_TIMEOUT_ID = 0;
  static constexpr uint32_t PUBLISH_TIMEOUT_ID = 1;
  static constexpr uint32_t POST_MODE_READ_TIMEOUT_ID = 2;
};

}  // namespace esphome::daikin_madoka

#endif
