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
#endif
#include "esphome/components/ld24xx/ld24xx.h"
#ifdef USE_LD2410S_VERSION
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#if defined(USE_NUMBER) && defined(USE_LD2410S_PARAMETERS)
#include "esphome/components/number/number.h"
#endif
#if defined(USE_SELECT) && defined(USE_LD2410S_PARAMETERS)
#include "esphome/components/select/select.h"
#endif

namespace esphome::ld2410s {

// Largest frame read here is the standard data frame: 4 header + 2 length + payload + 4 footer
static constexpr size_t RX_BUFFER_SIZE = 96;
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
  PARAMETER_COUNT,
};
static constexpr uint8_t PARAMETER_COUNT = static_cast<uint8_t>(Parameter::PARAMETER_COUNT);
// Response speed values, in the order of the select's options (Normal, Fast)
static constexpr uint8_t RESPONSE_SPEEDS[] PROGMEM = {5, 10};
static constexpr uint8_t RESPONSE_SPEED_COUNT = sizeof(RESPONSE_SPEEDS);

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
#if defined(USE_SELECT) && defined(USE_LD2410S_PARAMETERS)
  SUB_SELECT(response_speed)
#endif

 public:
  void setup() override { this->status_set_warning(); }  // cleared once the module acknowledged the init sequence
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
  void count_dropped_frame_() {
    if (this->dropped_frames_ < UINT8_MAX) {
      this->dropped_frames_++;
    }
  }
  void start_sequence_(const uint16_t *sequence, uint8_t length, uint32_t now);
#ifdef USE_LD2410S_PARAMETERS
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

  const uint16_t *sequence_{nullptr};  // PROGMEM; null while nothing is being sent
  uint32_t next_send_at_{0};
  uint32_t last_frame_at_{0};
  uint32_t last_rx_{0};
  uint32_t error_text_{0};  // the last four bytes outside a frame
#ifdef USE_LD2410S_PARAMETERS
  uint32_t parameters_changed_at_{0};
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
