#pragma once

#ifdef USE_ESP32

#include <array>
#include <string>
#include <span>

#include <esp_gattc_api.h>

#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "daikin_madoka_protocol.h"

namespace esphome::daikin_madoka {

namespace espbt = esphome::esp32_ble_tracker;

static constexpr uint16_t CMD_GET_SETTING_STATUS = 0x0020;
static constexpr uint16_t CMD_GET_OPERATION_MODE = 0x0030;
static constexpr uint16_t CMD_GET_SETPOINT = 0x0040;
static constexpr uint16_t CMD_GET_FAN_SPEED = 0x0050;
static constexpr uint16_t CMD_GET_SENSOR_INFORMATION = 0x0110;
static constexpr std::array<uint16_t, 5> POLL_CMDS{CMD_GET_SETTING_STATUS, CMD_GET_OPERATION_MODE, CMD_GET_SETPOINT,
                                                   CMD_GET_FAN_SPEED, CMD_GET_SENSOR_INFORMATION};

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
#ifdef USE_DAIKIN_MADOKA_DIAGNOSTICS
  void enable_diagnostics() { this->diagnostics_enabled_ = true; }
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
  bool write_frame_(uint16_t id, std::span<const uint8_t> args);
#ifdef USE_DAIKIN_MADOKA_DIAGNOSTICS
  void collect_diagnostics_(std::span<const uint8_t> msg);
  void interrupt_diagnostics_();
  bool diagnostics_enabled_{false};
  bool reading_diagnostics_{false};
  bool diagnostics_interrupted_{false};
  uint16_t diagnostic_cmd_{0};
  uint8_t diagnostic_energy_tag_{0};
  struct DiagnosticBuffer {
    std::array<char, 512> bytes;
    size_t size{0};
    bool overflow{false};
    void operator+=(char ch) {
      if (this->size < this->bytes.size()) {
        this->bytes[this->size++] = ch;
      } else {
        this->overflow = true;
      }
    }
    void operator+=(const char *s) {
      while (*s)
        *this += *s++;
    }
  };
  DiagnosticBuffer diagnostic_result_;
#endif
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
};

}  // namespace esphome::daikin_madoka

#endif
