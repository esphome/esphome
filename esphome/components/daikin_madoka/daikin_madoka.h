#pragma once

#ifdef USE_ESP32

#include <array>
#include <span>

#include <esp_gattc_api.h>

#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#ifdef USE_DAIKIN_MADOKA_HOURS
#include "esphome/components/sensor/sensor.h"
#endif
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "daikin_madoka_protocol.h"

namespace esphome::daikin_madoka {

namespace espbt = esphome::esp32_ble_tracker;

// Deepest backlog is one poll (5) plus each SET command once (4): a command queued again replaces
// its queued entry, and the readback poll is only queued once the queue has drained
static constexpr uint8_t QUERY_QUEUE_SIZE = 9;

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
#ifdef USE_DAIKIN_MADOKA_HOURS
  // In wire order, selectors 0x40 through 0x42.
  SUB_SENSORS((indoor_hours, "Indoor hours"), (fan_hours, "Fan hours"), (power_hours, "Powered hours"))
  // Totals since boot for diagnostic lambdas. They are independent of the per-connection retry limit.
  uint32_t hour_empty_count() const { return this->hour_empty_count_; }
  uint32_t hour_session_count() const { return this->hour_session_count_; }
  uint32_t hour_ack_count() const { return this->hour_ack_count_; }
  uint32_t hour_group_count() const { return this->hour_group_count_; }
  uint32_t hour_valid_count() const { return this->hour_valid_count_; }
  void enable_hour_request() { this->hour_request_enabled_ = true; }
  void set_hours_start_delay(uint32_t delay_ms) { this->hours_start_delay_ms_ = delay_ms; }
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

#ifdef USE_DAIKIN_MADOKA_HOURS
  static constexpr uint8_t HOUR_COUNT = 3;
  static constexpr uint32_t HOURS_WARMUP_ID = 0x30000;
  static constexpr uint32_t HOURS_ACCESS_ID = 0x30001;
  static constexpr uint32_t HOURS_GROUP_ID = 0x30002;
  static constexpr uint32_t HOURS_READ_ID = 0x30003;  // One per counter
  static constexpr uint32_t HOURS_EXPIRE_ID = HOURS_READ_ID + HOUR_COUNT;

  bool check_hours_link_();
  bool hours_busy_() const;
  void start_hours_();
  void stop_hours_(bool reauth = false);
  void schedule_hour_(uint8_t index, uint8_t step, uint32_t delay_ms);
  void schedule_hours_group_(uint8_t step, uint32_t delay_ms);
  void schedule_hour_retry_();
  void confirm_hour_access_();
  void request_hour_access_();
  void receive_hours_(std::span<const uint8_t> msg);

  uint32_t hour_empty_count_{0};
  uint32_t hour_session_count_{0};
  uint32_t hour_ack_count_{0};
  uint32_t hour_group_count_{0};
  uint32_t hour_valid_count_{0};
  uint32_t hours_start_delay_ms_{6700};
  uint8_t hour_request_attempts_{0};
  uint8_t pending_hours_{0};
  uint8_t probed_hours_{0};
  bool hour_request_enabled_ : 1 {false};
  bool hours_active_ : 1 {false};
  bool hour_warmup_finished_ : 1 {false};
  bool empty_hour_reply_ : 1 {false};
  bool hour_access_confirmed_ : 1 {false};
#endif
};

}  // namespace esphome::daikin_madoka

#endif
