#pragma once

#include "esphome/components/uart/uart.h"
#include "esphome/core/finite_set_mask.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/optional.h"

#include <array>
#include <cmath>
#include <span>

namespace esphome::mitsubishi_cn105 {

uint32_t get_loop_time_ms();

// PREAMBLE, packet type, HEADER_BYTE_1, HEADER_BYTE_2, payload length, payload, checksum
static constexpr size_t MAX_FRAME_SIZE = 32;
static constexpr size_t HEADER_LEN = 5;
static constexpr uint8_t PREAMBLE = 0xFC;
static constexpr uint8_t HEADER_BYTE_1 = 0x01;
static constexpr uint8_t HEADER_BYTE_2 = 0x30;

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
static constexpr uint8_t MIN_INSTALLER_FUNCTION = 101;
static constexpr uint8_t MAX_INSTALLER_FUNCTION = 163;
static constexpr uint8_t MIN_INSTALLER_SETTING = 1;
static constexpr uint8_t MAX_INSTALLER_SETTING = 3;
#endif

// The type byte sits between PREAMBLE and the fixed header bytes, so FrameHeader cannot check them
inline bool frame_header_valid(const uint8_t *frame) { return frame[2] == HEADER_BYTE_1 && frame[3] == HEADER_BYTE_2; }
// One checksum byte follows the payload
using PayloadLength = PayloadLengthU8<LengthField{.offset = HEADER_LEN - 1, .trailer = 1}>;
using Frame = FrameFormat<FrameHeader<PREAMBLE>, PayloadLength, CheckFirstBytes<HEADER_LEN, frame_header_valid>>;

class MitsubishiCN105 {
 public:
  enum class Mode : uint8_t {
    HEAT,
    DRY,
    COOL,
    FAN_ONLY,
    AUTO,
    UNKNOWN,
  };

  enum class FanMode : uint8_t {
    AUTO,
    QUIET,
    SPEED_1,
    SPEED_2,
    SPEED_3,
    SPEED_4,
    UNKNOWN,
  };

  enum class VaneMode : uint8_t {
    AUTO,
    POSITION_1,
    POSITION_2,
    POSITION_3,
    POSITION_4,
    POSITION_5,
    SWING,
    UNKNOWN,
  };

  // Positions are numbered from the far left (1) to the far right (5).
  enum class WideVaneMode : uint8_t {
    POSITION_1,  // far left
    POSITION_2,  // left
    POSITION_3,  // center
    POSITION_4,  // right
    POSITION_5,  // far right
    SPLIT,       // left and right
    SWING,
    UNKNOWN,
  };

  // Direction of the current run. 0x06 does not report it, so in AUTO it is inferred when the run starts.
  enum class RunDirection : uint8_t {
    RUN_DIRECTION_NONE,
    RUN_DIRECTION_HEATING,
    RUN_DIRECTION_COOLING,
  };

  struct Status {
    float target_temperature{NAN};
    float room_temperature{NAN};
    bool power_on{false};
    bool operating{false};  // held false while the unit winds down after a run ended
    Mode mode{Mode::UNKNOWN};
    FanMode fan_mode{FanMode::UNKNOWN};
    VaneMode vane_mode{VaneMode::UNKNOWN};
    WideVaneMode wide_vane_mode{WideVaneMode::UNKNOWN};
  };

  explicit MitsubishiCN105(uart::UARTDevice &device) : device_(device) {}

  void initialize();
  bool update();

  uint32_t get_update_interval() const { return this->update_interval_ms_; }
  void set_update_interval(uint32_t interval_ms) { this->update_interval_ms_ = interval_ms; }

  uint32_t get_telemetry_request_min_interval() const { return this->telemetry_request_min_interval_ms_; }
  bool is_telemetry_polling_enabled() const { return this->telemetry_request_min_interval_ms_ != SCHEDULER_DONT_RUN; }
  void set_telemetry_request_min_interval(uint32_t interval_ms) {
    this->telemetry_request_min_interval_ms_ = interval_ms;
  }

  const Status &status() const { return this->status_; }
  bool is_status_initialized() const {
    return this->is_telemetry_polling_enabled() ? !std::isnan(this->status_.room_temperature)
                                                : !std::isnan(this->status_.target_temperature);
  }
  bool is_temperature_encoding_b() const { return this->property_context_.use_temperature_encoding_b; }

  void set_power(bool power_on);
  void set_target_temperature(float target_temperature);
  void set_mode(Mode mode);
  void set_fan_mode(FanMode fan_mode);
  void set_vane_mode(VaneMode vane_mode);
  void set_wide_vane_mode(WideVaneMode mode);
  void set_remote_temperature(float temperature);
  void clear_remote_temperature();
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  // Requests queue until the current UART transaction and pending climate commands finish.
  bool request_installer_settings() { return this->request_installer_operation_(); }
  // Set a supported function using fresh settings from the indoor unit.
  bool request_installer_setting(int code, int value) {
    // M & P Series function table (pp. 2-5) documents settings 1-3 for writes; current values may include 0.
    // https://www.mitsubishitechinfo.ca/sites/default/files/Function%20Settings%20List.pdf#page=2
    if (code < MIN_INSTALLER_FUNCTION || code > MAX_INSTALLER_FUNCTION || value < MIN_INSTALLER_SETTING ||
        value > MAX_INSTALLER_SETTING || !this->request_installer_operation_())
      return false;
    this->installer_function_ = static_cast<uint8_t>(code);
    this->installer_new_value_ = static_cast<uint8_t>(value);
    return true;
  }
  // Returns the reported value, including zero; nullopt means absent, ambiguous, or unavailable data.
  optional<uint8_t> installer_setting(uint8_t code) const;
  enum class InstallerResult : uint8_t {
    INSTALLER_RESULT_IDLE,
    INSTALLER_RESULT_PENDING,
    INSTALLER_RESULT_READ,
    INSTALLER_RESULT_VERIFIED,
    INSTALLER_RESULT_REFUSED,
    INSTALLER_RESULT_FAILED
  };
  InstallerResult installer_result() const { return this->installer_result_; }
  bool installer_restore_failed() const { return this->installer_restore_failed_; }
#endif
  RunDirection run_direction() const { return this->run_direction_; }

 protected:
  enum class State : uint8_t {
    NOT_CONNECTED,
    CONNECTING,
    CONNECTED,
    UPDATING_STATUS,
    STATUS_UPDATED,
    DEFERRED_STATUS_REQUEST,
    SCHEDULE_NEXT_STATUS_UPDATE,
    WAITING_FOR_SCHEDULED_STATUS_UPDATE,
    APPLYING_SETTINGS,
    SETTINGS_APPLIED,
    READ_TIMEOUT,
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
    STATE_READING_INSTALLER_SETTINGS,
    STATE_WRITING_INSTALLER_SETTINGS,
#endif
  };

  enum class PropertyId : uint8_t {
    TEMPERATURE = 0,
    POWER = 1,
    MODE = 2,
    FAN = 3,
    VANE = 4,
    WIDE_VANE = 5,
    REMOTE_TEMPERATURE = 6
  };

  struct UpdateFlags {
    void set(PropertyId id) { this->mask_.insert(id); }
    void clear(PropertyId id) { this->mask_.erase(id); }
    bool any() const { return !this->mask_.empty(); }
    bool contains(PropertyId id) const { return this->mask_.count(id); }
    bool contains_only(PropertyId id) const { return this->mask_.get_mask() == Mask{id}.get_mask(); }

   protected:
    using Mask =
        FiniteSetMask<PropertyId, DefaultBitPolicy<PropertyId, static_cast<int>(PropertyId::REMOTE_TEMPERATURE) + 1>>;
    Mask mask_;
  };

  // An early refresh reads 0x06 after a mode or power change; it is spent until the next regular telemetry read.
  enum class TelemetryRefresh : uint8_t {
    TELEMETRY_REFRESH_NONE,
    TELEMETRY_REFRESH_REQUESTED,
    TELEMETRY_REFRESH_SPENT,
  };

  struct PropertyContext {
    bool use_temperature_encoding_b : 1 {false};
    bool set_wide_vane_high_bit : 1 {false};
  };

  friend struct Property;

  void set_state_(State new_state);
  void did_transition_(State to);
  bool process_rx_packet_(uint8_t type, const uint8_t *payload, size_t len);
  bool process_status_packet_(const uint8_t *payload, size_t len);
  bool parse_status_payload_(uint8_t msg_type, const uint8_t *payload, size_t len);
  void send_packet_(std::span<const uint8_t> packet);
  void update_status_();
  bool should_request_telemetry_() const;
  bool is_telemetry_interval_elapsed_() const;
  bool is_early_telemetry_refresh_() const;
  bool is_refresh_due_() const;
  void request_telemetry_refresh_();
  uint8_t next_status_msg_type_() const;
  bool take_status_changed_();
  bool is_operating_status_unsupported_() const {
    return this->operating_status_misses_ >= OPERATING_STATUS_MAX_MISSES;
  }
  bool hold_if_run_ended_(bool was_on, Mode was_mode);
  void save_unsent_power_and_mode_();
  void update_run_direction_(bool was_operating);
  void apply_settings_();
  bool has_timed_out_(uint32_t timeout) const { return ((get_loop_time_ms() - this->operation_start_ms_) >= timeout); }
  void set_remote_temperature_half_deg_(uint8_t temperature_half_deg);
  static bool should_transition(State from, State to);
  static const LogString *state_to_string(State state);

  uart::UARTDevice &device_;
  // Default 1s; legacy climate-owned hub compatibility relies on this when update_interval is omitted.
  // Remove legacy note in 2027.2.0.
  uint32_t update_interval_ms_{1000};
  uint32_t status_update_wait_credit_ms_{0};
  uint32_t operation_start_ms_{0};
  // Default 60s; legacy climate-owned hub compatibility relies on this when current_temperature_min_interval is
  // omitted. Remove legacy note in 2027.2.0.
  uint32_t telemetry_request_min_interval_ms_{60000};
  uint32_t last_telemetry_update_ms_{0};
  uint32_t wind_down_read_ms_{0};
  uint32_t last_rx_ms_{0};
  Status status_{};
  State state_{State::NOT_CONNECTED};
  UpdateFlags pending_updates_;
  PropertyContext property_context_;
  LengthFrameReader<MAX_FRAME_SIZE, Frame> reader_;
  uint8_t current_status_msg_type_{0};
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  bool request_installer_operation_();
  bool prepare_installer_write_();
  void finish_installer_operation_();
  void restore_installer_status_();
  bool has_pending_climate_settings_() const {
    return this->pending_updates_.any() && !this->pending_updates_.contains_only(PropertyId::REMOTE_TEMPERATURE);
  }
  Status installer_saved_status_{};
  std::array<std::array<uint8_t, 16>, 2> installer_pages_{};
  std::array<std::array<uint8_t, 16>, 2> installer_expected_pages_{};
  std::array<uint8_t, 16> installer_restore_payload_{};
  InstallerResult installer_result_{InstallerResult::INSTALLER_RESULT_IDLE};
  uint8_t installer_function_{0};  // Zero selects a read-only transaction.
  uint8_t installer_new_value_{0};
  uint8_t installer_write_code_{0};
  uint8_t installer_read_code_{0};
  // Nonzero after a restore has been queued and until the write ends or the connection resets.
  uint8_t installer_restore_attempt_{0};
  bool installer_restore_pending_ : 1 {false};
  bool installer_restore_failed_ : 1 {false};
  bool installer_recovery_write_ : 1 {false};
  bool installer_pages_valid_ : 1 {false};
  bool installer_read_received_ : 1 {false};  // Also used for the write acknowledgement.
  bool installer_verify_ : 1 {false};
  bool installer_page1_valid_ : 1 {false};
#endif

  static constexpr uint8_t REMOTE_TEMPERATURE_DISABLED = 0;
  uint8_t remote_temperature_half_deg_{REMOTE_TEMPERATURE_DISABLED};
  bool status_changed_ : 1 {false};
  bool has_telemetry_update_ : 1 {false};  // last_telemetry_update_ms_ is set
  TelemetryRefresh telemetry_refresh_ : 2 {TelemetryRefresh::TELEMETRY_REFRESH_NONE};
  // Consecutive 0x06 timeouts; 0x06 is no longer requested once it reaches the maximum.
  uint8_t operating_status_misses_ : 2 {0};
  static constexpr uint8_t OPERATING_STATUS_MAX_MISSES = 3;
  RunDirection run_direction_ : 2 {RunDirection::RUN_DIRECTION_NONE};
  // Non-zero while a "running" 0x06 report is taken as wind-down from the previous mode or power state: one plus the
  // number of 0x06 reads since the hold started. The last read was at wind_down_read_ms_.
  uint8_t wind_down_reads_ : 4 {0};
  // Power and mode before the first local change that has not been sent yet; the hold starts from what is sent.
  bool unsent_from_power_on_ : 1 {false};
  Mode unsent_from_mode_ : 3 {Mode::UNKNOWN};
  static constexpr uint8_t WIND_DOWN_HELD_READS = 9;
};

}  // namespace esphome::mitsubishi_cn105
