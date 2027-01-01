#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/helpers.h"
#include "esphome/components/uart/uart.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/sensor/sensor_with_dedup.h"
#endif
#include "esphome/components/ld24xx/ld24xx.h"
#if defined(USE_LD2410S_VERSION) || defined(USE_LD2410S_SERIAL_NUMBER) || \
    (defined(USE_TEXT_SENSOR) && defined(USE_LD2410S_STANDARD_OUTPUT))
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#if defined(USE_NUMBER) && defined(USE_LD2410S_PARAMETERS)
#include "esphome/components/number/number.h"
#endif
#if defined(USE_LD2410S_CALIBRATION_START) || defined(USE_LD2410S_STANDARD_OUTPUT)
#include "esphome/core/preferences.h"
#endif
#if defined(USE_SELECT) && (defined(USE_LD2410S_PARAMETERS) || defined(USE_LD2410S_STANDARD_OUTPUT))
#include "esphome/components/select/select.h"
#endif

namespace esphome::ld2410s {

// Largest frame read here is the engineering data frame: 4 header + 2 length + 89 payload + 4 footer
static constexpr size_t RX_BUFFER_SIZE = 100;
static_assert(RX_BUFFER_SIZE <= 255, "frame lengths are kept in a byte");
// Minimal output: header, state, distance low, distance high, footer
using ShortDataFrameFormat = FrameFormat<FrameHeader<0x6E>, FrameFixedLength<5>>;

/// The module's common parameters, in the order they are written and the parameter read answers them. The module
/// checks the nearest and the farthest gate against the other's current value, so the nearest gate goes first.
enum class Parameter : uint8_t {
  PARAMETER_MIN_DISTANCE,
  PARAMETER_MAX_DISTANCE,
  PARAMETER_NO_DELAY,
  PARAMETER_STATUS_FREQUENCY,
  PARAMETER_DISTANCE_FREQUENCY,
  PARAMETER_RESPONSE_SPEED,
#ifdef USE_LD2410S_WAKE_UP_EXTENSION
  PARAMETER_WAKE_UP_RANGE_EXTENSION,
#endif
#ifdef USE_LD2410S_ABSENCE_CHECK
  PARAMETER_ABSENCE_CHECK,
#endif
#ifdef USE_LD2410S_CALIBRATION_FACTORS
  PARAMETER_CONFIRM_FACTOR,
  PARAMETER_STILL_FACTOR,
#endif
  PARAMETER_COUNT,
};
static constexpr uint8_t PARAMETER_COUNT = static_cast<uint8_t>(Parameter::PARAMETER_COUNT);
// Response speed values, in the order of the select's options (Normal, Fast)
static constexpr uint8_t RESPONSE_SPEEDS[] PROGMEM = {5, 10};
static constexpr uint8_t RESPONSE_SPEED_COUNT = sizeof(RESPONSE_SPEEDS);
#ifdef USE_LD2410S_STANDARD_OUTPUT
/// The module's report types, as the output mode command and the select's options number them
enum class OutputMode : uint8_t {
  OUTPUT_MODE_MINIMAL,      // state and distance only, the module's default after every restart
  OUTPUT_MODE_STANDARD,     // plus the target's gate and the energy of every gate
  OUTPUT_MODE_ENGINEERING,  // plus the internal state and the module's timers
  OUTPUT_MODE_COUNT,
};
#endif
#if defined(USE_LD2410S_STANDARD_OUTPUT) || defined(USE_LD2410S_FACTORY_RESET) || defined(USE_LD2410S_THRESHOLDS)
// Distance gates of 0.7 m the module reports energy and takes thresholds for
static constexpr uint8_t GATE_COUNT = 16;
#endif
#ifdef USE_LD2410S_THRESHOLDS
/// The gate threshold tables, in dB, in the order of the detection states that use them
enum class Threshold : uint8_t {
  THRESHOLD_TRIGGER,  // state 0: the first movement
  THRESHOLD_CONFIRM,  // state 1: confirms that movement before presence is reported
  THRESHOLD_HOLD,     // state 2: every movement above it keeps presence
  THRESHOLD_STILL,    // state 3: a person sitting still, gates 0 to 7 only
  THRESHOLD_COUNT,
};
static constexpr uint8_t THRESHOLD_COUNT = static_cast<uint8_t>(Threshold::THRESHOLD_COUNT);
#endif

class LD2410SComponent final : public Component, public uart::UARTDevice {
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(has_target)
#endif
#ifdef USE_SENSOR
  SUB_SENSOR_WITH_DEDUP(distance, uint16_t)
#endif
#ifdef USE_LD2410S_VERSION
  SUB_TEXT_SENSOR(version)
#endif
#ifdef USE_LD2410S_SERIAL_NUMBER
  SUB_TEXT_SENSOR(serial_number)
#endif
#if defined(USE_SELECT) && defined(USE_LD2410S_PARAMETERS)
  SUB_SELECT(response_speed)
#endif
#ifdef USE_LD2410S_CALIBRATION
#ifdef USE_SENSOR
  SUB_SENSOR_WITH_DEDUP(calibration_progress, uint8_t)
#endif
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(calibration_running)
#endif
#endif
#if defined(USE_NUMBER) && defined(USE_LD2410S_CALIBRATION_START)
  SUB_NUMBER(scan_time)
#endif
#if defined(USE_SELECT) && defined(USE_LD2410S_STANDARD_OUTPUT)
  SUB_SELECT(output_mode)
#endif
#if defined(USE_SENSOR) && defined(USE_LD2410S_STANDARD_OUTPUT)
  SUB_SENSOR(detection_state)
  SUB_SENSOR_WITH_DEDUP(target_gate, uint8_t)
  SUB_SENSOR_WITH_DEDUP(hold_remaining, uint16_t)
  SUB_SENSOR_WITH_DEDUP(absence_check_progress, uint8_t)
#endif
#if defined(USE_TEXT_SENSOR) && defined(USE_LD2410S_STANDARD_OUTPUT)
  SUB_TEXT_SENSOR(detection_state)
#endif

 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  /// Store a parameter in the module's units; loop() then writes all of them to the module.
  /// Returns false, and changes nothing, until the module's own values have been read.
#ifdef USE_LD2410S_PARAMETERS
  bool set_parameter(Parameter parameter, uint8_t value);
#ifdef USE_NUMBER
  void set_number(Parameter parameter, number::Number *number) {
    this->numbers_[static_cast<uint8_t>(parameter)] = number;
  }
  /// Writes the number's parameter and publishes the step the module got.
  void control_number(number::Number *number, float value);
#endif
#ifdef USE_SELECT
  void control_response_speed(select::Select *select, size_t index);
#endif
#ifdef USE_LD2410S_THRESHOLDS
  void set_threshold_number(Threshold table, uint8_t gate, number::Number *number) {
    this->threshold_numbers_[static_cast<uint8_t>(table)][gate] = number;
  }
  /// Stores the number's gate threshold; loop() then writes the changed gates to the module.
  void control_threshold(number::Number *number, float value);
#endif
#endif
#ifdef USE_LD2410S_CALIBRATION_START
  /// Starts the module's automatic threshold generation with the pressed button's factors (dB); the area must be
  /// empty while it runs.
  void start_calibration(uint8_t trigger_factor, uint8_t hold_factor);
#ifdef USE_NUMBER
  /// Stores the scan time on this device; the module gets it with the next calibration.
  void control_scan_time(number::Number *number, float value);
#endif
#endif
#ifdef USE_LD2410S_STANDARD_OUTPUT
#ifdef USE_SENSOR
  void set_energy_sensor(uint8_t gate, sensor::Sensor *sensor) { this->energy_sensors_[gate].set_sensor(sensor); }
#endif
  /// Picks the module's report type: minimal, standard with the energy of every gate, or engineering.
  void set_output_mode(OutputMode mode);
#ifdef USE_SELECT
  void control_output_mode(select::Select *select, size_t index);
#endif
#endif
#ifdef USE_LD2410S_STATE_LOCK
  /// Test only: holds the module's detection in one state (0 to 3) until unlock_state() or a module restart.
  void lock_state(uint8_t state);
  void unlock_state() { this->write_state_lock_(0); }
#endif
#ifdef USE_LD2410S_FACTORY_RESET
  /// Writes every stored parameter and all four gate threshold tables with the values the module takes when its
  /// settings flash is empty, then reads the parameters back.
  void factory_reset();
#endif

 protected:
  /// Returns false for bytes that are not a real frame.
  bool handle_frame_(const uint8_t *frame, uint8_t len);
  /// Returns false for a data frame whose state byte is impossible, so it counts as dropped.
  bool handle_data_frame_(const uint8_t *payload, uint16_t len, bool standard);
  bool handle_command_ack_(const uint8_t *payload, uint16_t len);
#ifdef USE_LD2410S_PARAMETERS
  bool handle_parameters_(const uint8_t *values, uint16_t len);
#endif
  bool handle_version_(const uint8_t *values, uint16_t len);
#ifdef USE_LD2410S_SERIAL_NUMBER
  /// Returns false when the answer is cut short.
  bool handle_serial_number_(const uint8_t *values, uint16_t len);
#endif
#ifdef USE_LD2410S_THRESHOLDS
  /// Returns false when the answer is cut short.
  bool handle_thresholds_(uint8_t table, const uint8_t *values, uint16_t len);
  void publish_thresholds_(uint8_t table);
#endif
#ifdef USE_LD2410S_STANDARD_OUTPUT
  /// Publishes the detection state and, from standard frames (target_gate_distance >= 0), the gate of the target.
  void publish_detection_(uint8_t state, int32_t target_gate_distance);
#ifdef USE_SENSOR
  void handle_energy_(const uint8_t *values, uint8_t state);
  /// The timers of an engineering frame's payload.
  void handle_engineering_(const uint8_t *payload);
#endif
#endif
#ifdef USE_LD2410S_STATE_LOCK
  /// Returns false, and writes nothing, when the module cannot take the lock now.
  bool write_state_lock_(uint8_t value);
#endif
#ifdef USE_LD2410S_CALIBRATION
  void handle_calibration_progress_(uint16_t progress, uint32_t now);
  /// True from the start of a calibration session until the scan is over and settled.
  bool scanning_() const;
  /// Runs the whole init again: the module restarted at the end of the scan.
  void finish_calibration_(uint32_t now);
#endif
  void count_dropped_frame_() {
    if (this->dropped_frames_ < UINT8_MAX) {
      this->dropped_frames_++;
    }
  }
  void start_sequence_(const uint16_t *sequence, uint8_t length, uint32_t now);
#if defined(USE_LD2410S_PARAMETERS) || defined(USE_LD2410S_STANDARD_OUTPUT)
  /// Starts a configuration session after the pause, keeping presence through the detection restart it causes.
  void start_session_(const uint16_t *sequence, uint8_t length, uint32_t now);
#endif
#ifdef USE_LD2410S_FACTORY_RESET
  void start_factory_reset_(uint32_t now);
#endif
  void restart_init_(uint32_t at);
  void run_sequence_(uint32_t now);
  /// Moves to the next command of the sequence, after the pause; ends the sequence after its last command.
  void next_step_(uint32_t now);
  uint16_t current_command_() const;
  void send_command_(uint16_t command);
  /// Logs once when the bytes outside a frame start an error text the module prints when it stops.
  void check_error_text_(uint8_t c);
  void publish_target_(bool target, uint16_t distance);
#ifdef USE_LD2410S_PARAMETERS
  void publish_parameters_();
#endif
#if defined(USE_NUMBER) && defined(USE_LD2410S_PARAMETERS)
  /// Shows every number as unknown, for values the module did not confirm.
  void unpublish_numbers_();

  number::Number *numbers_[PARAMETER_COUNT]{};  // null for parameters without a number
#endif
#ifdef USE_LD2410S_THRESHOLDS
  number::Number *threshold_numbers_[THRESHOLD_COUNT][GATE_COUNT]{};  // null for gates without a number
#endif
#if defined(USE_SENSOR) && defined(USE_LD2410S_STANDARD_OUTPUT)
  sensor::SensorWithDedup<uint8_t> energy_sensors_[GATE_COUNT]{};
#endif

  const uint16_t *sequence_{nullptr};  // PROGMEM; null while nothing is being sent
  uint32_t next_send_at_{0};
  uint32_t last_frame_at_{0};
  uint32_t last_rx_{0};
#ifdef USE_LD2410S_STANDARD_OUTPUT
  uint32_t output_mode_sent_at_{0};  // when the module last acknowledged the output mode
#endif
#ifdef USE_LD2410S_CALIBRATION
  uint32_t last_progress_at_{0};
#endif
#if defined(USE_SELECT) && defined(USE_LD2410S_STANDARD_OUTPUT)
  ESPPreferenceObject output_mode_pref_;
#endif
#ifdef USE_LD2410S_CALIBRATION_START
  ESPPreferenceObject scan_time_pref_;
  uint16_t scan_time_{120};  // seconds
  uint8_t trigger_factor_{2};
  uint8_t hold_factor_{1};
#endif
  uint32_t error_text_{0};  // the last four bytes outside a frame
#ifdef USE_LD2410S_PARAMETERS
  uint32_t parameters_changed_at_{0};
#ifdef USE_LD2410S_THRESHOLDS
  uint32_t thresholds_changed_at_{0};
  uint16_t thresholds_changed_[THRESHOLD_COUNT]{};     // one bit per gate still to be written
  uint16_t thresholds_sent_{0};                        // gates of the threshold write waiting for its acknowledgement
  uint8_t thresholds_[THRESHOLD_COUNT][GATE_COUNT]{};  // dB; the wire field is 32 bits
  uint8_t thresholds_known_{0};                        // one bit per table the module answered since the last init
#endif
  uint32_t presence_held_at_{0};
  uint8_t parameters_[PARAMETER_COUNT]{};  // all fit a byte: gates, seconds, tenths of a hertz, speed
#endif
  LengthFrameReader<RX_BUFFER_SIZE, ld24xx::CmdFrameFormat, ld24xx::DataFrameFormat, ShortDataFrameFormat> reader_;
  uint8_t sequence_len_{0};
  uint8_t step_{0};
  uint8_t step_timeouts_{0};
  uint8_t dropped_frames_{0};  // since the last accepted data frame, saturates at 255
  uint8_t failed_inits_{0};    // sessions given up unfinished since the last init finished, up to 4
#ifdef USE_LD2410S_FACTORY_RESET
  uint8_t factory_reset_attempts_{0};  // sessions started for the pending reset
  bool factory_reset_pending_{false};  // kept through a re-init, so an interrupted reset runs again
#endif
#ifdef USE_LD2410S_CALIBRATION
  uint8_t calibration_progress_{0};  // percent, last reported by the module
  bool calibrating_{false};
#endif
#ifdef USE_LD2410S_CALIBRATION_START
  bool calibration_pending_{false};
#endif
#if defined(USE_SENSOR) && defined(USE_LD2410S_STANDARD_OUTPUT)
  uint8_t energy_last_frame_[GATE_COUNT * 4]{};  // raw energy bytes of the last frame, to skip repeats
  uint8_t energy_zero_frames_[GATE_COUNT]{};     // new frames in a row with a raw 0, up to ENERGY_ZERO_FRAMES
#endif
#ifdef USE_LD2410S_STANDARD_OUTPUT
  Deduplicator<uint8_t> detection_state_{};
  OutputMode output_mode_{OutputMode::OUTPUT_MODE_MINIMAL};
  bool output_mode_pending_{false};
#endif
#ifdef USE_LD2410S_STATE_LOCK
  uint8_t state_lock_{0};  // the state lock parameter's value to write: 0x10 + state, or 0
  bool state_lock_pending_{false};
#endif
  bool awaiting_ack_{false};
  bool init_done_{false};
  bool error_text_logged_{false};
  bool firmware_supported_{false};  // the module reported firmware 1.1.1 in the current init
#ifdef USE_LD2410S_PARAMETERS
  bool parameters_known_{false};  // the module answered the parameter read at least once
  bool parameters_dirty_{false};
  bool target_{false};         // presence in the module's last frame
  bool presence_held_{false};  // presence stays published through a write session until the module confirms it
#endif
};

}  // namespace esphome::ld2410s
