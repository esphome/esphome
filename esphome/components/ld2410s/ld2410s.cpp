#include "ld2410s.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::ld2410s {

ESPHOME_LOG_TAG(TAG, "ld2410s");

using ld24xx::CMD_FRAME_FOOTER;
using ld24xx::CMD_FRAME_HEADER;
static constexpr uint8_t SHORT_DATA_FRAME_FOOTER = 0x62;
using ld24xx::HEADER_FOOTER_SIZE;
// After the header and the two byte length
static constexpr uint8_t LONG_PAYLOAD_POS = ld24xx::PayloadLength::PAYLOAD_AT;

static constexpr uint16_t CMD_CONFIRMATION = 0x0100;  // set in the command word of an acknowledgement
static constexpr uint16_t CONFIG_MODE_START_CMD = 0x00FF;
static constexpr uint16_t CONFIG_MODE_START_VALUE = 0x0001;
static constexpr uint16_t CONFIG_MODE_END_CMD = 0x00FE;
static constexpr uint16_t VERSION_READ_CMD = 0x0000;
#ifdef USE_LD2410S_SERIAL_NUMBER
static constexpr uint16_t SERIAL_NUMBER_READ_CMD = 0x0011;
static constexpr uint8_t SERIAL_NUMBER_MAX_LENGTH = 32;
#endif
#ifdef USE_LD2410S_CALIBRATION_START
static constexpr uint16_t CALIBRATION_CMD = 0x0009;
#endif
static constexpr uint16_t PARAMETERS_WRITE_CMD = 0x0070;
static constexpr uint16_t PARAMETERS_READ_CMD = 0x0071;
static constexpr uint16_t OUTPUT_MODE_SWITCH_CMD = 0x007A;
// The output mode value is six bytes: all zero selects minimal frames, the third byte 1 standard frames and 2
// engineering frames
static constexpr uint8_t OUTPUT_MODE_SIZE = 6;
#ifdef USE_LD2410S_STANDARD_OUTPUT
static constexpr uint8_t OUTPUT_MODE_POS = 2;
#endif
#ifdef USE_LD2410S_STATE_LOCK
// Parameter key of the state lock: 0x10 + state holds the detection in that state, 0 runs it normally
static constexpr uint16_t STATE_LOCK_KEY = 0x0000;
#endif
// The parameter write carries a 16-bit key and a 32-bit value per parameter, the read only the keys
static constexpr uint8_t PARAMETER_KEY_SIZE = 2;
static constexpr uint8_t PARAMETER_VALUE_SIZE = 4;
static constexpr uint8_t PARAMETERS_WRITE_SIZE = PARAMETER_COUNT * (PARAMETER_KEY_SIZE + PARAMETER_VALUE_SIZE);
#if defined(USE_LD2410S_FACTORY_RESET) || defined(USE_LD2410S_THRESHOLDS)
// Each threshold table has a write and a read command, two apart per table: trigger 0x72/0x73, confirm 0x74/0x75,
// hold 0x76/0x77, still 0x78/0x79
static constexpr uint16_t THRESHOLD_FIRST_WRITE_CMD = 0x0072;
static constexpr uint8_t THRESHOLD_TABLES = 4;
static constexpr bool is_threshold_cmd(uint16_t command) {
  return command >= THRESHOLD_FIRST_WRITE_CMD && command < THRESHOLD_FIRST_WRITE_CMD + 2 * THRESHOLD_TABLES;
}
static constexpr bool is_threshold_write_cmd(uint16_t command) {
  return is_threshold_cmd(command) && (command & 1) == 0;
}
static constexpr uint8_t threshold_table(uint16_t command) { return (command - THRESHOLD_FIRST_WRITE_CMD) / 2; }
// A threshold write carries all 16 gates; at 108 bytes it is the longest burst the module takes without a pause,
// and a longer one can lock it up
static constexpr uint8_t THRESHOLDS_WRITE_SIZE = GATE_COUNT * (PARAMETER_KEY_SIZE + PARAMETER_VALUE_SIZE);
static constexpr uint8_t CMD_FRAME_MAX_SIZE = LONG_PAYLOAD_POS + 2 + THRESHOLDS_WRITE_SIZE + sizeof(CMD_FRAME_FOOTER);
static_assert(CMD_FRAME_MAX_SIZE == 108, "the module's longest burst");
#else
static constexpr uint8_t CMD_FRAME_MAX_SIZE = LONG_PAYLOAD_POS + 2 + PARAMETERS_WRITE_SIZE + sizeof(CMD_FRAME_FOOTER);
#endif
#ifdef USE_LD2410S_THRESHOLDS
PROGMEM_STRING_TABLE(ThresholdNames, "Trigger", "Confirm", "Hold", "Still");
static bool any_gate_changed(const uint16_t (&changed)[THRESHOLD_COUNT]) {
  return std::any_of(std::begin(changed), std::end(changed), [](uint16_t gates) { return gates != 0; });
}
#endif
#ifdef USE_LD2410S_FACTORY_RESET
// The values a module with firmware 1.1.1 takes by itself while its settings flash is empty: every stored parameter
// (all but the state lock 0x00) as key and value, nearest gate first
static constexpr uint8_t FACTORY_PARAMETER_COUNT = 13;
static constexpr uint8_t FACTORY_PARAMETERS[FACTORY_PARAMETER_COUNT][2] PROGMEM = {
    {0x0A, 0}, {0x05, 12}, {0x01, 4}, {0x02, 40}, {0x03, 2}, {0x04, 2},   {0x06, 40},
    {0x07, 6}, {0x08, 1},  {0x09, 1}, {0x0B, 5},  {0x0C, 5}, {0x0D, 120},
};
// The same values in Parameter order
static constexpr uint8_t FACTORY_COMMON_PARAMETERS[PARAMETER_COUNT] PROGMEM = {
    0, 12, 40, 40, 5, 5,
#ifdef USE_LD2410S_WAKE_UP_EXTENSION
    4,
#endif
#ifdef USE_LD2410S_ABSENCE_CHECK
    6,
#endif
#ifdef USE_LD2410S_CALIBRATION_FACTORS
    2, 1,
#endif
};
// Gate thresholds in dB, in the order of their write commands
static constexpr uint8_t FACTORY_THRESHOLDS[THRESHOLD_TABLES][GATE_COUNT] PROGMEM = {
    {48, 42, 36, 34, 32, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31},  // trigger
    {43, 40, 35, 35, 33, 33, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},  // confirm
    {45, 42, 36, 33, 32, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},  // hold
    {42, 38, 29, 28, 28, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25},  // still
};
static_assert(FACTORY_PARAMETER_COUNT <= GATE_COUNT, "the factory parameters fit the frame");
// Interrupted resets in a row before the reset is given up
static constexpr uint8_t MAX_FACTORY_RESET_ATTEMPTS = 3;
#endif
// Keys of the parameters, in Parameter order
#ifdef USE_LD2410S_PARAMETERS
static constexpr uint16_t PARAMETER_KEYS[] PROGMEM = {
    0x000A, 0x0005, 0x0006, 0x0002, 0x000C, 0x000B,
#ifdef USE_LD2410S_WAKE_UP_EXTENSION
    0x0001,  // the wake-up range extension, undocumented
#endif
#ifdef USE_LD2410S_ABSENCE_CHECK
    0x0007,
#endif
#ifdef USE_LD2410S_CALIBRATION_FACTORS
    0x0004, 0x0009,
#endif
};
static_assert(sizeof(PARAMETER_KEYS) / sizeof(PARAMETER_KEYS[0]) == PARAMETER_COUNT, "one key per parameter");
#ifdef USE_NUMBER
// Module units to number units: 0.7 m gates, seconds, tenths of a hertz (number.py uses the same)
static constexpr float PARAMETER_SCALES[] PROGMEM = {
    0.7f,  0.7f, 1.0f, 0.1f, 0.1f, 1.0f,
#ifdef USE_LD2410S_WAKE_UP_EXTENSION
    1.0f,
#endif
#ifdef USE_LD2410S_ABSENCE_CHECK
    1.03f,  // the module's absence check unit, measured on a module as about 1.03 s
#endif
#ifdef USE_LD2410S_CALIBRATION_FACTORS
    1.0f,  1.0f,
#endif
};
// The number shows a parameter in its units; the absence check length in whole seconds
static float parameter_to_number(uint8_t index, uint8_t raw) {
  const float value = raw * PARAMETER_SCALES[index];
#ifdef USE_LD2410S_ABSENCE_CHECK
  if (index == static_cast<uint8_t>(Parameter::PARAMETER_ABSENCE_CHECK))
    return roundf(value);
#endif
  return value;
}
static_assert(sizeof(PARAMETER_SCALES) / sizeof(PARAMETER_SCALES[0]) == PARAMETER_COUNT, "one scale per parameter");
#endif
#endif
// The version answer: 4 bytes device type, then major, minor and patch as 16-bit words
static constexpr uint8_t VERSION_TYPE_SIZE = 4;
static constexpr uint8_t VERSION_SIZE = VERSION_TYPE_SIZE + 3 * 2;
// The only firmware whose commands are known; older and newer ones differ, so on them nothing but the version read
// and leaving configuration mode is sent, and the module only passes on its reports
static constexpr uint16_t SUPPORTED_FIRMWARE[] PROGMEM = {1, 1, 1};

// Everything the module needs at start: configuration mode on, read the version, read the parameters when an
// entity shows them, pick the output mode, configuration mode off; the steps between the version read and the end
// are sent only on firmware 1.1.1
static constexpr uint16_t INIT_SEQUENCE[] PROGMEM = {
    CONFIG_MODE_START_CMD,
    VERSION_READ_CMD,
#ifdef USE_LD2410S_SERIAL_NUMBER
    SERIAL_NUMBER_READ_CMD,
#endif
#ifdef USE_LD2410S_PARAMETERS
    PARAMETERS_READ_CMD,
#endif
#ifdef USE_LD2410S_THRESHOLDS
    0x0073,
    0x0075,
    0x0077,
    0x0079,
#endif
    OUTPUT_MODE_SWITCH_CMD,
    CONFIG_MODE_END_CMD,
};
#ifdef USE_LD2410S_THRESHOLDS
// Tables without a changed gate are not written; all four are read back afterwards
static constexpr uint16_t THRESHOLDS_WRITE_SEQUENCE[] PROGMEM = {
    CONFIG_MODE_START_CMD, 0x0072, 0x0074, 0x0076, 0x0078, 0x0073, 0x0075, 0x0077, 0x0079, CONFIG_MODE_END_CMD};
static constexpr uint8_t THRESHOLDS_WRITE_SEQUENCE_LENGTH =
    sizeof(THRESHOLDS_WRITE_SEQUENCE) / sizeof(THRESHOLDS_WRITE_SEQUENCE[0]);
#endif
#ifdef USE_LD2410S_PARAMETERS
// The read after the write publishes what the module stored
static constexpr uint16_t WRITE_SEQUENCE[] PROGMEM = {CONFIG_MODE_START_CMD, PARAMETERS_WRITE_CMD, PARAMETERS_READ_CMD,
                                                      CONFIG_MODE_END_CMD};
#endif
#ifdef USE_LD2410S_FACTORY_RESET
// One session, so an interrupted reset is never left half written; the read publishes what the module stored
static constexpr uint16_t FACTORY_RESET_SEQUENCE[] PROGMEM = {CONFIG_MODE_START_CMD,
                                                              PARAMETERS_WRITE_CMD,
                                                              0x0072,
                                                              0x0074,
                                                              0x0076,
                                                              0x0078,
                                                              PARAMETERS_READ_CMD,
#ifdef USE_LD2410S_THRESHOLDS
                                                              0x0073,
                                                              0x0075,
                                                              0x0077,
                                                              0x0079,
#endif
                                                              CONFIG_MODE_END_CMD};
static constexpr uint8_t FACTORY_RESET_SEQUENCE_LENGTH =
    sizeof(FACTORY_RESET_SEQUENCE) / sizeof(FACTORY_RESET_SEQUENCE[0]);
#endif
static constexpr uint8_t INIT_SEQUENCE_LENGTH = sizeof(INIT_SEQUENCE) / sizeof(INIT_SEQUENCE[0]);
#ifdef USE_LD2410S_STANDARD_OUTPUT
static constexpr uint16_t OUTPUT_MODE_SEQUENCE[] PROGMEM = {CONFIG_MODE_START_CMD, OUTPUT_MODE_SWITCH_CMD,
                                                            CONFIG_MODE_END_CMD};
static constexpr uint8_t OUTPUT_MODE_SEQUENCE_LENGTH = sizeof(OUTPUT_MODE_SEQUENCE) / sizeof(OUTPUT_MODE_SEQUENCE[0]);
#ifdef USE_SELECT
static constexpr uint8_t OUTPUT_MODE_COUNT = static_cast<uint8_t>(OutputMode::OUTPUT_MODE_COUNT);
#endif
// The module goes back to minimal frames after every restart; minimal frames this long after it took standard output
// mean it restarted (frames already on the way arrive sooner)
static constexpr uint32_t OUTPUT_MODE_LOST_MS = 2000;
#endif
#ifdef USE_LD2410S_STATE_LOCK
// Writes only the state lock parameter
static constexpr uint16_t STATE_LOCK_SEQUENCE[] PROGMEM = {CONFIG_MODE_START_CMD, PARAMETERS_WRITE_CMD,
                                                           CONFIG_MODE_END_CMD};
static constexpr uint8_t STATE_LOCK_SEQUENCE_LENGTH = sizeof(STATE_LOCK_SEQUENCE) / sizeof(STATE_LOCK_SEQUENCE[0]);
#endif
#ifdef USE_LD2410S_CALIBRATION_START
// The scan starts when the module leaves configuration mode; it then sends only progress reports
static constexpr uint16_t CALIBRATION_SEQUENCE[] PROGMEM = {CONFIG_MODE_START_CMD, CALIBRATION_CMD,
                                                            CONFIG_MODE_END_CMD};
static constexpr uint8_t CALIBRATION_SEQUENCE_LENGTH = sizeof(CALIBRATION_SEQUENCE) / sizeof(CALIBRATION_SEQUENCE[0]);
#endif
#ifdef USE_LD2410S_CALIBRATION
static constexpr uint8_t CALIBRATION_DONE = 100;  // progress is in percent
// Progress reports come about every 260 ms; this long without one means the scan ended unseen
static constexpr uint32_t CALIBRATION_SILENCE_MS = 10000;
// A command within about 1 s after the 100 % report went unanswered and left the module silent until a power cycle,
// so the next command waits this long; the module also restarts at the end of the scan
static constexpr uint32_t CALIBRATION_SETTLE_MS = 5000;
// Shortest gap between the last progress report and the first presence report after the module's restart
static constexpr uint32_t CALIBRATION_RESTART_MS = 2000;
#endif
#ifdef USE_LD2410S_PARAMETERS
static constexpr uint8_t WRITE_SEQUENCE_LENGTH = sizeof(WRITE_SEQUENCE) / sizeof(WRITE_SEQUENCE[0]);
#endif
static constexpr uint8_t STEP_MAX_TIMEOUTS = 2;
static constexpr uint32_t ACK_TIMEOUT_MS = 300;
static constexpr uint32_t COMMAND_GAP_MS = 300;     // pause after an acknowledgement before the next command
static constexpr uint32_t REINIT_PAUSE_MS = 15000;  // pause before starting over after the module stopped answering
// Inits that failed in a row (about a minute) before the module counts as locked up
static constexpr uint8_t MAX_FAILED_INITS = 4;
static constexpr uint32_t LINK_TIMEOUT_MS = 5000;  // the module streams frames continuously; silence means it is gone
// The module ignores commands for 3 s after power-on, and the device usually powers up together with it
static constexpr uint32_t BOOT_WAIT_MS = 3500;
#ifdef USE_LD2410S_PARAMETERS
// Every write erases flash pages in the module, so changes are written together this long after the last one
static constexpr uint32_t WRITE_DELAY_MS = 1000;
// Leaving configuration mode restarts the module's detection, which reports no presence until it confirms it again
// (up to about 6 s for a person sitting still); presence is kept this long after a write session starts
static constexpr uint32_t PRESENCE_HOLD_MS = 10000;
#endif

static constexpr uint8_t DATA_TYPE_STANDARD = 0x01;
static constexpr uint8_t ENGINEERING_INTERNAL_STATE_POS = 2;
static constexpr uint8_t ENGINEERING_SHIFT = 1;  // the internal state moves the distance and later fields one byte
// A state locked from the vendor's tool for a test is reported with 0x10 added
static constexpr uint8_t LOCKED_STATE_FIRST = 0x10;
static constexpr uint8_t LOCKED_STATE_LAST = 0x13;
#ifdef USE_LD2410S_STANDARD_OUTPUT
// Standard frame payload: type, state, distance (2), the target's gate as its distance in cm (2), then 16 energy
// values of 32 bits
static constexpr uint8_t TARGET_GATE_POS = 4;
static constexpr uint16_t GATE_WIDTH_CM = 70;
static constexpr uint8_t ENERGY_POS = 6;
static constexpr uint8_t STANDARD_PAYLOAD_SIZE = ENERGY_POS + GATE_COUNT * 4;
// Engineering frame payload: type, state, internal state, distance (2), target gate distance (2), farthest and nearest
// gate, three measurement periods in 1/256 s (2 each), no-delay time (2), hold timer in frames (2), absence check
// length in units of 4 frames (2), absence check counter in frames (2), an unknown byte, the found-again flag, then the
// 16 energies
static constexpr uint8_t DATA_TYPE_ENGINEERING = 0x02;
static constexpr uint8_t ENGINEERING_DISTANCE_PERIOD_POS = 11;
static constexpr uint8_t ENGINEERING_HOLD_TIMER_POS = 17;
static constexpr uint8_t ENGINEERING_ABSENCE_LENGTH_POS = 19;
static constexpr uint8_t ENGINEERING_ABSENCE_COUNTER_POS = 21;
static constexpr uint8_t ENGINEERING_ENERGY_POS = 25;
static constexpr uint8_t ENGINEERING_PAYLOAD_SIZE = ENGINEERING_ENERGY_POS + GATE_COUNT * 4;
static constexpr uint16_t PERIOD_TICKS_PER_S = 256;
static constexpr uint8_t ABSENCE_CHECK_FRAMES_PER_UNIT = 4;
// New frames in a row with a raw 0 before a gate's energy shows as unknown: a single one follows every state change
static constexpr uint8_t ENERGY_ZERO_FRAMES = 3;
PROGMEM_STRING_TABLE(DetectionStateNames, "Clear", "Presence check", "Presence", "Absence check");
#endif
#ifdef USE_LD2410S_CALIBRATION
static constexpr uint8_t DATA_TYPE_CALIBRATION = 0x03;
#endif
static constexpr uint32_t FLUSH_GAP_MS = 250;  // idle time before a partial frame is searched, as in read_frames()
// The module prints these as text on its UART when it stops: "========= Error State =========",
// "PY32_SPI_Read_Regs Error", "Error: ..."; matched on the first four characters outside a frame
static constexpr uint32_t ERROR_TEXT_STARTS[] PROGMEM = {
    encode_uint32('=', '=', '=', '='),
    encode_uint32('P', 'Y', '3', '2'),
    encode_uint32('E', 'r', 'r', 'o'),
};
static constexpr uint8_t ERROR_TEXT_COUNT = sizeof(ERROR_TEXT_STARTS) / sizeof(ERROR_TEXT_STARTS[0]);
PROGMEM_STRING_TABLE(ErrorTextNames, "Error State", "PY32 SPI error", "Error");

void LD2410SComponent::setup() {
  this->status_set_warning();  // cleared once the module acknowledged the init sequence
#if defined(USE_SELECT) && defined(USE_LD2410S_STANDARD_OUTPUT)
  // The init sends the restored mode
  if (this->output_mode_select_ != nullptr) {
    this->output_mode_pref_ = this->output_mode_select_->make_entity_preference<uint8_t>();
    uint8_t mode;
    if (this->output_mode_pref_.load(&mode) && mode < OUTPUT_MODE_COUNT)
      this->output_mode_ = static_cast<OutputMode>(mode);
    this->output_mode_select_->publish_state(static_cast<size_t>(this->output_mode_));
  }
#endif
#if defined(USE_NUMBER) && defined(USE_LD2410S_CALIBRATION_START)
  if (this->scan_time_number_ != nullptr) {
    this->scan_time_pref_ = this->scan_time_number_->make_entity_preference<uint16_t>();
    uint16_t scan_time;
    if (this->scan_time_pref_.load(&scan_time) && scan_time >= this->scan_time_number_->traits.get_min_value() &&
        scan_time <= this->scan_time_number_->traits.get_max_value())
      this->scan_time_ = scan_time;
    this->scan_time_number_->publish_state(this->scan_time_);
  }
#endif
}

void LD2410SComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "LD2410S:");
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Has Target", this->has_target_binary_sensor_);
#endif
#ifdef USE_SENSOR
  LOG_SENSOR_WITH_DEDUP("  ", "Distance", this->distance_sensor_);
#endif
#ifdef USE_LD2410S_VERSION
  LOG_TEXT_SENSOR("  ", "Version", this->version_text_sensor_);
#endif
#ifdef USE_LD2410S_SERIAL_NUMBER
  LOG_TEXT_SENSOR("  ", "Serial Number", this->serial_number_text_sensor_);
#endif
#if defined(USE_NUMBER) && defined(USE_LD2410S_PARAMETERS)
  for (auto *number : this->numbers_) {
    LOG_NUMBER("  ", "Setting", number);
  }
#endif
#if defined(USE_SELECT) && defined(USE_LD2410S_PARAMETERS)
  LOG_SELECT("  ", "Response Speed", this->response_speed_select_);
#endif
#ifdef USE_LD2410S_CALIBRATION_START
#ifdef USE_NUMBER
  LOG_NUMBER("  ", "Scan Time", this->scan_time_number_);
#endif
#endif
#if defined(USE_SENSOR) && defined(USE_LD2410S_STANDARD_OUTPUT)
  LOG_SENSOR("  ", "Detection State", this->detection_state_sensor_);
  LOG_SENSOR_WITH_DEDUP("  ", "Target Gate", this->target_gate_sensor_);
  LOG_SENSOR_WITH_DEDUP("  ", "Hold Remaining", this->hold_remaining_sensor_);
  LOG_SENSOR_WITH_DEDUP("  ", "Absence Check Progress", this->absence_check_progress_sensor_);
  bool needs_output_mode = this->target_gate_sensor_.has_sensor() || this->hold_remaining_sensor_.has_sensor() ||
                           this->absence_check_progress_sensor_.has_sensor();
  for (auto &energy_sensor : this->energy_sensors_) {
    LOG_SENSOR_WITH_DEDUP("  ", "Energy", energy_sensor);
    needs_output_mode |= energy_sensor.has_sensor();
  }
#ifdef USE_SELECT
  needs_output_mode &= this->output_mode_select_ == nullptr;
#endif
  if (needs_output_mode) {
    ESP_LOGW(TAG, "  Energy, target gate and timer sensors stay empty without the output_mode select");
  }
#endif
#if defined(USE_TEXT_SENSOR) && defined(USE_LD2410S_STANDARD_OUTPUT)
  LOG_TEXT_SENSOR("  ", "Detection State", this->detection_state_text_sensor_);
#endif
#if defined(USE_SELECT) && defined(USE_LD2410S_STANDARD_OUTPUT)
  LOG_SELECT("  ", "Output Mode", this->output_mode_select_);
#endif
#ifdef USE_LD2410S_CALIBRATION
#ifdef USE_SENSOR
  LOG_SENSOR_WITH_DEDUP("  ", "Calibration Progress", this->calibration_progress_sensor_);
#endif
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Calibration Running", this->calibration_running_binary_sensor_);
#endif
#endif
}

void LD2410SComponent::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  auto handler = [this](const uint8_t *frame, size_t len) { return this->handle_frame_(frame, len); };
  // read_frames() with the bytes outside a frame also going to the error text check
  if (const size_t count = this->available()) {
    this->last_rx_ = now;
    auto on_byte = [this, &handler](uint8_t c) {
      this->check_error_text_(c);
      this->reader_.feed(c, handler);
    };
    if (!this->read_available<16>(on_byte, count)) {
      ESP_LOGV(TAG, "UART read failed");
    }
  } else if (this->reader_.length() != 0 && now - this->last_rx_ >= FLUSH_GAP_MS) {
    this->reader_.flush(handler);
  }
#ifdef USE_LD2410S_CALIBRATION
  if (this->calibrating_) {
    const bool done = this->calibration_progress_ >= CALIBRATION_DONE;
    if (now - this->last_progress_at_ > (done ? CALIBRATION_SETTLE_MS : CALIBRATION_SILENCE_MS)) {
      if (!done) {
        ESP_LOGW(TAG, "Calibration reports stopped at %u%%", this->calibration_progress_);
      }
      this->finish_calibration_(now);
    }
  }
  // Commands during the scan could disturb it, so other work waits until it is over and settled
  const bool idle = !this->calibrating_;
#else
  const bool idle = true;
#endif
  if (this->sequence_ == nullptr && idle) {
    if (!this->init_done_) {
      // Only the first init gets here; a frame shows the module is already up
      if (this->last_frame_at_ != 0 || now >= BOOT_WAIT_MS)
        this->start_sequence_(INIT_SEQUENCE, INIT_SEQUENCE_LENGTH, now);
#ifdef USE_LD2410S_FACTORY_RESET
    } else if (this->factory_reset_pending_) {
      this->start_factory_reset_(now);
#endif
#ifdef USE_LD2410S_PARAMETERS
    } else if (this->parameters_dirty_ && this->parameters_known_ &&
               now - this->parameters_changed_at_ >= WRITE_DELAY_MS) {
      this->start_session_(WRITE_SEQUENCE, WRITE_SEQUENCE_LENGTH, now);
#endif
#ifdef USE_LD2410S_THRESHOLDS
    } else if (any_gate_changed(this->thresholds_changed_) && now - this->thresholds_changed_at_ >= WRITE_DELAY_MS) {
      this->start_session_(THRESHOLDS_WRITE_SEQUENCE, THRESHOLDS_WRITE_SEQUENCE_LENGTH, now);
#endif
#ifdef USE_LD2410S_STANDARD_OUTPUT
    } else if (this->output_mode_pending_ && this->firmware_supported_) {  // other firmware gets no mode at all
      this->start_session_(OUTPUT_MODE_SEQUENCE, OUTPUT_MODE_SEQUENCE_LENGTH, now);
#endif
#ifdef USE_LD2410S_STATE_LOCK
    } else if (this->state_lock_pending_) {
      this->state_lock_pending_ = false;
      this->start_session_(STATE_LOCK_SEQUENCE, STATE_LOCK_SEQUENCE_LENGTH, now);
#endif
#ifdef USE_LD2410S_CALIBRATION_START
    } else if (this->calibration_pending_ && !(this->parameters_dirty_ && this->parameters_known_)
#ifdef USE_LD2410S_THRESHOLDS
               && !any_gate_changed(this->thresholds_changed_)
#endif
    ) {
      // A change waiting for its write goes out first; the scan blocks writes until it is over
      this->calibration_pending_ = false;
      this->start_session_(CALIBRATION_SEQUENCE, CALIBRATION_SEQUENCE_LENGTH, now);
#endif
    }
  }
  this->run_sequence_(now);
#ifdef USE_LD2410S_PARAMETERS
#ifdef USE_LD2410S_CALIBRATION
  // The scan sends no presence reports, so a frame queued before it is no reason to end the hold
  const bool hold_runs = !this->scanning_();
#else
  const bool hold_runs = true;
#endif
  if (this->presence_held_ && hold_runs && now - this->presence_held_at_ > PRESENCE_HOLD_MS) {
    this->presence_held_ = false;
    // The frames held back said nobody is there; publish it now, the module may not report again for a while
    if (!this->target_)
      this->publish_target_(false, 0);
  }
#endif
  // The module sends no reports in configuration mode; a session has its own timeouts, and the link check runs from
  // its end. At the end of a scan the module restarts and is silent for a while; the scan's own timeouts cover that.
  if (this->init_done_ && idle && this->sequence_ == nullptr && now - this->last_frame_at_ > LINK_TIMEOUT_MS) {
    // The count tells real silence apart from frames that never parse (wrong baud rate or firmware)
    ESP_LOGW(TAG, "No data for %" PRIu32 " s (%u frames dropped), starting over", LINK_TIMEOUT_MS / 1000,
             this->dropped_frames_);
    this->dropped_frames_ = 0;
    this->restart_init_(now);
  }
}

#ifdef USE_LD2410S_PARAMETERS
bool LD2410SComponent::set_parameter(Parameter parameter, uint8_t value) {
  // All six are written together, so the other five must be the module's own values
  if (!this->init_done_) {
    ESP_LOGW(TAG, "Parameters not read yet, change ignored");
    return false;
  }
  if (!this->firmware_supported_) {
    ESP_LOGW(TAG, "Settings are only changed on firmware 1.1.1");
    return false;
  }
  if (!this->parameters_known_) {
    ESP_LOGW(TAG, "The module reported a parameter out of range, changes are disabled");
    return false;
  }
#ifdef USE_LD2410S_CALIBRATION
  // The module restarts at the end of the scan and its settings are read again then
  if (this->scanning_()) {
    ESP_LOGW(TAG, "Settings are not changed while the calibration runs");
    return false;
  }
#endif
  const uint8_t index = static_cast<uint8_t>(parameter);
  if (this->parameters_[index] == value)
    return true;  // nothing to write
  // The values as they would be after this change
  auto after = [&](Parameter p) { return p == parameter ? value : this->parameters_[static_cast<uint8_t>(p)]; };
  // The module would move the farthest gate by itself instead
  const bool nearest_changed = parameter == Parameter::PARAMETER_MIN_DISTANCE;
  if (nearest_changed || parameter == Parameter::PARAMETER_MAX_DISTANCE) {
    const uint8_t nearest = after(Parameter::PARAMETER_MIN_DISTANCE);
    const uint8_t farthest = after(Parameter::PARAMETER_MAX_DISTANCE);
    if (nearest >= farthest) {
      ESP_LOGW(TAG, "Nearest gate %u must be below farthest gate %u, %s first", nearest, farthest,
               nearest_changed ? LOG_STR_LITERAL("raise the max distance") : LOG_STR_LITERAL("lower the min distance"));
      return false;
    }
  }
  // In presence the module measures once every status / distance wake-ups (integer division): a distance frequency
  // above the status frequency holds presence for hours, and a remainder makes the hold shorter than no_delay
  if (parameter == Parameter::PARAMETER_STATUS_FREQUENCY || parameter == Parameter::PARAMETER_DISTANCE_FREQUENCY) {
    const uint8_t status = after(Parameter::PARAMETER_STATUS_FREQUENCY);
    const uint8_t distance = after(Parameter::PARAMETER_DISTANCE_FREQUENCY);
    if (distance == 0 || status % distance != 0) {
      // Changing one value at a time can need a step in between (8/8 Hz to 3/1.5 Hz), so name the value that always
      // fits instead of the one to change first
      ESP_LOGW(TAG,
               "Status reporting frequency %.1f Hz must be a whole multiple of the distance reporting frequency "
               "%.1f Hz; a distance reporting frequency of 0.5 Hz fits every status reporting frequency",
               status * 0.1f, distance * 0.1f);
      return false;
    }
  }
  this->parameters_[index] = value;
  // Written by loop() once no sequence is running and no change came for WRITE_DELAY_MS
  this->parameters_dirty_ = true;
  this->parameters_changed_at_ = App.get_loop_component_start_time();
  return true;
}

#ifdef USE_NUMBER
void LD2410SComponent::control_number(number::Number *number, float value) {
  for (uint8_t i = 0; i < PARAMETER_COUNT; i++) {
    if (this->numbers_[i] != number)
      continue;
    // Show the step the module got, not a value between two steps
    const uint8_t raw = lroundf(value / PARAMETER_SCALES[i]);  // the schema keeps every parameter within a byte
    if (this->set_parameter(static_cast<Parameter>(i), raw)) {
      number->publish_state(parameter_to_number(i, raw));
    } else if (this->parameters_known_) {
      number->publish_state(parameter_to_number(i, this->parameters_[i]));  // the stored value
    }
    return;
  }
}
#endif

#ifdef USE_SELECT
void LD2410SComponent::control_response_speed(select::Select *select, size_t index) {
  if (this->set_parameter(Parameter::PARAMETER_RESPONSE_SPEED, progmem_read_byte(&RESPONSE_SPEEDS[index])))
    select->publish_state(index);
}
#endif
#endif

#ifdef USE_LD2410S_CALIBRATION_START
void LD2410SComponent::start_calibration(uint8_t trigger_factor, uint8_t hold_factor) {
  if (!this->init_done_ || !this->firmware_supported_) {
    ESP_LOGW(TAG, "Calibration needs the module set up with firmware 1.1.1");
    return;
  }
  if (this->calibrating_ || this->calibration_pending_ || this->sequence_ == CALIBRATION_SEQUENCE) {
    ESP_LOGW(TAG, "Calibration already running");
    return;
  }
  ESP_LOGI(TAG, "Starting calibration, keep the area empty for %u s", this->scan_time_);
  // Each button carries its own factors, so they are taken with the press
  this->trigger_factor_ = trigger_factor;
  this->hold_factor_ = hold_factor;
  this->calibration_pending_ = true;
}

#ifdef USE_NUMBER
void LD2410SComponent::control_scan_time(number::Number *number, float value) {
  this->scan_time_ = lroundf(value);  // the schema keeps it within 10 to 600 s
  this->scan_time_pref_.save(&this->scan_time_);
  number->publish_state(this->scan_time_);
}
#endif
#endif

#ifdef USE_LD2410S_CALIBRATION
void LD2410SComponent::handle_calibration_progress_(uint16_t progress, uint32_t now) {
  ESP_LOGV(TAG, "Calibration progress %u%%", progress);
  // The settle time runs from the first 100 % report. One seen while not calibrating (this device booted right
  // then) starts it too: a command within the next second would lock the module up.
  // A repeated 100 % report starts nothing; a lower one after it is a new scan (from the vendor's tool) that the init
  // must not disturb
  const bool was_scanning = this->calibrating_ && this->calibration_progress_ < CALIBRATION_DONE;
  if (this->calibrating_ && this->calibration_progress_ >= CALIBRATION_DONE && progress >= CALIBRATION_DONE)
    return;
  this->last_progress_at_ = now;
  this->calibration_progress_ = progress;
  this->calibrating_ = true;
  if (progress < CALIBRATION_DONE && !was_scanning) {
    // Also a scan started before this device booted, or from the vendor's tool
#ifdef USE_BINARY_SENSOR
    PUBLISH_STATE(this->calibration_running_binary_sensor_, true);
#endif
  }
#ifdef USE_SENSOR
  SAFE_PUBLISH_SENSOR(this->calibration_progress_sensor_, this->calibration_progress_);
#endif
  if (this->calibration_progress_ >= CALIBRATION_DONE) {
    ESP_LOGI(TAG, "Calibration done");
#ifdef USE_BINARY_SENSOR
    PUBLISH_STATE(this->calibration_running_binary_sensor_, false);
#endif
  }
}

bool LD2410SComponent::scanning_() const {
#ifdef USE_LD2410S_CALIBRATION_START
  // The scan starts as soon as the module takes the end of configuration mode, before its acknowledgement
  if (this->sequence_ == CALIBRATION_SEQUENCE)
    return true;
#endif
  return this->calibrating_;
}

void LD2410SComponent::finish_calibration_(uint32_t now) {
  this->calibrating_ = false;
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->calibration_running_binary_sensor_, false);
#endif
#ifdef USE_LD2410S_PARAMETERS
  // A hold kept through the scan runs again from its end, until the first report after the module's restart
  if (this->presence_held_)
    this->presence_held_at_ = now;
#endif
  // The module restarted with new thresholds and in minimal output; its first session ends after the first
  // acknowledgement, which the wake-up handling covers
  this->init_done_ = false;
  this->start_sequence_(INIT_SEQUENCE, INIT_SEQUENCE_LENGTH, now);
}
#endif

#ifdef USE_LD2410S_STANDARD_OUTPUT
void LD2410SComponent::set_output_mode(OutputMode mode) {
  if (this->output_mode_ == mode)
    return;
#ifdef USE_SENSOR
  memset(this->energy_last_frame_, 0, sizeof(this->energy_last_frame_));  // the first frame has no previous one
  memset(this->energy_zero_frames_, 0, sizeof(this->energy_zero_frames_));
  if (mode == OutputMode::OUTPUT_MODE_MINIMAL) {
    for (auto &energy_sensor : this->energy_sensors_)
      energy_sensor.publish_state_unknown();
    this->target_gate_sensor_.publish_state_unknown();
  }
  if (this->output_mode_ == OutputMode::OUTPUT_MODE_ENGINEERING) {
    this->hold_remaining_sensor_.publish_state_unknown();
    this->absence_check_progress_sensor_.publish_state_unknown();
  }
#endif
  this->output_mode_ = mode;
  // Cleared when a mode command is built, so a change after the init sent its mode gets a session of its own
  this->output_mode_pending_ = true;
}

#ifdef USE_SELECT
void LD2410SComponent::control_output_mode(select::Select *select, size_t index) {
  this->set_output_mode(static_cast<OutputMode>(index));  // the select only offers the modes
  const uint8_t mode = index;
  this->output_mode_pref_.save(&mode);
  select->publish_state(index);
}
#endif
#endif

#ifdef USE_LD2410S_STATE_LOCK
void LD2410SComponent::lock_state(uint8_t state) {
  // The schema checks a constant; a lambda can return any value, which would write a lock the module does not know
  if (state > 3) {
    ESP_LOGW(TAG, "State %u cannot be locked, the module has states 0 to 3", state);
    return;
  }
  if (this->write_state_lock_(LOCKED_STATE_FIRST + state)) {
    ESP_LOGW(TAG,
             "Locking the detection in state %u: presence follows the lock, not the room, until it is unlocked or "
             "the module restarts; every lock writes all settings to flash",
             state);
  }
}

bool LD2410SComponent::write_state_lock_(uint8_t value) {
  if (!this->init_done_ || !this->firmware_supported_) {
    ESP_LOGW(TAG, "The state lock needs the module set up with firmware 1.1.1");
    return false;
  }
#ifdef USE_LD2410S_CALIBRATION
  if (this->scanning_()) {
    ESP_LOGW(TAG, "The state lock is not changed while the calibration runs");
    return false;
  }
#endif
  this->state_lock_ = value;
  this->state_lock_pending_ = true;
  return true;
}
#endif

#ifdef USE_LD2410S_FACTORY_RESET
void LD2410SComponent::factory_reset() {
  if (!this->init_done_ || !this->firmware_supported_) {
    ESP_LOGW(TAG, "Factory reset needs the module set up with firmware 1.1.1");
    return;
  }
#ifdef USE_LD2410S_CALIBRATION
  if (this->scanning_()) {
    ESP_LOGW(TAG, "Factory reset ignored while the calibration runs");
    return;
  }
#endif
  ESP_LOGI(TAG, "Writing the factory settings");
  progmem_memcpy(this->parameters_, FACTORY_COMMON_PARAMETERS, sizeof(this->parameters_));
#ifdef USE_LD2410S_THRESHOLDS
  // The reset writes every gate; a change after the press is compared with the factory value, not the old one
  memset(this->thresholds_changed_, 0, sizeof(this->thresholds_changed_));
  static_assert(sizeof(FACTORY_THRESHOLDS) == sizeof(this->thresholds_), "one factory value per threshold");
  progmem_memcpy(this->thresholds_, FACTORY_THRESHOLDS, sizeof(this->thresholds_));
  this->thresholds_known_ = (1U << THRESHOLD_COUNT) - 1;
  for (uint8_t table = 0; table < THRESHOLD_COUNT; table++)
    this->publish_thresholds_(table);
#endif
  this->parameters_known_ = true;
  this->parameters_dirty_ = false;  // the reset writes these values; a change made after the press is written next
  this->factory_reset_pending_ = true;
  this->factory_reset_attempts_ = 0;
  this->publish_parameters_();
}

void LD2410SComponent::start_factory_reset_(uint32_t now) {
  if (++this->factory_reset_attempts_ > MAX_FACTORY_RESET_ATTEMPTS) {
    ESP_LOGE(TAG, "Factory reset failed %u times, given up; the module may keep a mix of old and factory settings",
             MAX_FACTORY_RESET_ATTEMPTS);
    this->factory_reset_pending_ = false;
    // An interrupted session ends with an init that reads back what the module kept; after a rejected write that
    // init has already run
    if (this->sequence_ == FACTORY_RESET_SEQUENCE)
      this->restart_init_(now);
    return;
  }
  this->start_session_(FACTORY_RESET_SEQUENCE, FACTORY_RESET_SEQUENCE_LENGTH, now);
}
#endif

#if defined(USE_LD2410S_PARAMETERS) || defined(USE_LD2410S_STANDARD_OUTPUT)
void LD2410SComponent::start_session_(const uint16_t *sequence, uint8_t length, uint32_t now) {
#ifdef USE_LD2410S_PARAMETERS
#ifdef USE_LD2410S_STATE_LOCK
  // A lock or unlock changes the state on purpose, so presence follows it at once
  const bool hold = sequence != STATE_LOCK_SEQUENCE;
#else
  const bool hold = true;
#endif
  // A second session while the first one's hold runs restarts the detection again, so the hold starts over
  if (!hold) {
    this->presence_held_ = false;  // a hold left from an earlier session would hide the locked state
  } else if (this->presence_held_ || this->target_) {
    this->presence_held_ = true;
    // now may lie in the future (after the pause); the hold runs from this loop's time
    this->presence_held_at_ = App.get_loop_component_start_time();
  }
#endif
  // Keep the pause after the last acknowledgement; a start time further ahead than that is long past,
  // and after 2^31 ms the run_sequence_() check would read it as the future
  const bool in_gap = this->next_send_at_ - now <= COMMAND_GAP_MS;
  this->start_sequence_(sequence, length, in_gap ? this->next_send_at_ : now);
}
#endif

void LD2410SComponent::restart_init_(uint32_t at) {
  this->init_done_ = false;
  this->firmware_supported_ = false;  // read again before any other command
  this->status_set_warning();         // cleared again when the new init sequence is acknowledged
#ifdef USE_LD2410S_PARAMETERS
  // The module's own values count again once it is set up anew
  if (this->parameters_dirty_) {
    ESP_LOGW(TAG, "Dropping the pending parameter change, the module's values are read back");
  }
  this->parameters_dirty_ = false;
  this->parameters_known_ = false;  // a refused value may sit in parameters_ until the read replaces it
#endif
#ifdef USE_LD2410S_THRESHOLDS
  if (any_gate_changed(this->thresholds_changed_)) {
    ESP_LOGW(TAG, "Dropping the pending threshold changes, the module's values are read back");
  }
  memset(this->thresholds_changed_, 0, sizeof(this->thresholds_changed_));
  this->thresholds_known_ = 0;
#endif
  this->start_sequence_(INIT_SEQUENCE, INIT_SEQUENCE_LENGTH, at);
}

void LD2410SComponent::start_sequence_(const uint16_t *sequence, uint8_t length, uint32_t now) {
  this->sequence_ = sequence;
  this->sequence_len_ = length;
  this->step_ = 0;
  this->step_timeouts_ = 0;
  this->awaiting_ack_ = false;
  this->next_send_at_ = now;
}

uint16_t LD2410SComponent::current_command_() const { return progmem_read_uint16(&this->sequence_[this->step_]); }

void LD2410SComponent::run_sequence_(uint32_t now) {
  if (this->sequence_ == nullptr || static_cast<int32_t>(now - this->next_send_at_) < 0) {
    return;
  }
#ifdef USE_LD2410S_CALIBRATION
  // A command during the scan or right after it leaves the module silent until a power cycle; this also holds an
  // init that started before the first progress report was read (after a restart of this device)
  if (this->calibrating_) {
    this->next_send_at_ = now + COMMAND_GAP_MS;
    return;
  }
#endif
  const uint16_t command = this->current_command_();
  bool skip = !this->firmware_supported_ && command != CONFIG_MODE_START_CMD && command != VERSION_READ_CMD &&
              command != CONFIG_MODE_END_CMD;
#ifdef USE_LD2410S_THRESHOLDS
  // Every write saves all settings to flash, so a table with no changed gate is not written
  if (is_threshold_write_cmd(command) && !this->awaiting_ack_) {
    skip |= this->thresholds_changed_[threshold_table(command)] == 0
#ifdef USE_LD2410S_FACTORY_RESET
            && this->sequence_ != FACTORY_RESET_SEQUENCE
#endif
        ;
  }
#endif
  if (skip) {
    this->next_step_(now);
    return;
  }
#ifdef USE_LD2410S_CALIBRATION_START
  // The scan started when the module took the end of configuration mode; sending it again would stop the scan
  if (this->awaiting_ack_ && this->sequence_ == CALIBRATION_SEQUENCE && command == CONFIG_MODE_END_CMD) {
    ESP_LOGD(TAG, "No acknowledgement for the calibration start, waiting for the progress reports");
    this->next_step_(now);
    return;
  }
#endif
  if (this->awaiting_ack_) {
    if (++this->step_timeouts_ > STEP_MAX_TIMEOUTS) {
      ESP_LOGW(TAG, "No acknowledgement for command %04X, starting over in %" PRIu32 " s", command,
               REINIT_PAUSE_MS / 1000);
      // Leave configuration mode whatever state the module is in, then begin again
      this->send_command_(CONFIG_MODE_END_CMD);
      // The module has no watchdog: once it locked up, only switching its power off and on brings it back. A lost
      // link or a rejected write is not counted; a command it keeps rejecting is, as setup then never finishes either
      if (this->failed_inits_ < MAX_FAILED_INITS) {
        this->failed_inits_++;
        if (this->failed_inits_ == MAX_FAILED_INITS) {
          ESP_LOGE(TAG, "The module did not finish setup %u times in a row, switch its power off and on",
                   MAX_FAILED_INITS);
          this->status_set_error();
        }
      }
      this->restart_init_(now + REINIT_PAUSE_MS);
      return;
    }
    ESP_LOGD(TAG, "No acknowledgement for command %04X, resending", command);
  }
  this->send_command_(command);
  this->awaiting_ack_ = true;
  this->next_send_at_ = now + ACK_TIMEOUT_MS;
}

void LD2410SComponent::send_command_(uint16_t command) {
  uint8_t frame[CMD_FRAME_MAX_SIZE];
  progmem_memcpy(frame, CMD_FRAME_HEADER, HEADER_FOOTER_SIZE);
  uint8_t pos = LONG_PAYLOAD_POS;
  put_le16(frame + pos, command);
  pos += 2;
  switch (command) {
    case OUTPUT_MODE_SWITCH_CMD:
      memset(&frame[pos], 0, OUTPUT_MODE_SIZE);
#ifdef USE_LD2410S_STANDARD_OUTPUT
      frame[pos + OUTPUT_MODE_POS] = static_cast<uint8_t>(this->output_mode_);
      this->output_mode_pending_ = false;  // this frame carries the latest choice
#endif
      pos += OUTPUT_MODE_SIZE;
      break;
    case CONFIG_MODE_START_CMD:
      put_le16(frame + pos, CONFIG_MODE_START_VALUE);
      pos += 2;
      break;
#ifdef USE_LD2410S_CALIBRATION_START
    case CALIBRATION_CMD:
      put_le16(frame + pos, this->trigger_factor_);
      put_le16(frame + pos + 2, this->hold_factor_);
      put_le16(frame + pos + 4, this->scan_time_);
      pos += 6;
      break;
#endif
#ifdef USE_LD2410S_PARAMETERS
    case PARAMETERS_READ_CMD:
    case PARAMETERS_WRITE_CMD: {
#ifdef USE_LD2410S_STATE_LOCK
      if (command == PARAMETERS_WRITE_CMD && this->sequence_ == STATE_LOCK_SEQUENCE) {
        put_le16(frame + pos, STATE_LOCK_KEY);
        put_le32(frame + pos + PARAMETER_KEY_SIZE, this->state_lock_);
        pos += PARAMETER_KEY_SIZE + PARAMETER_VALUE_SIZE;
        break;
      }
#endif
#ifdef USE_LD2410S_FACTORY_RESET
      if (command == PARAMETERS_WRITE_CMD && this->sequence_ == FACTORY_RESET_SEQUENCE) {
        for (const auto &entry : FACTORY_PARAMETERS) {
          put_le16(frame + pos, progmem_read_byte(&entry[0]));
          put_le32(frame + pos + PARAMETER_KEY_SIZE, progmem_read_byte(&entry[1]));
          pos += PARAMETER_KEY_SIZE + PARAMETER_VALUE_SIZE;
        }
        break;
      }
#endif
      for (uint8_t i = 0; i < PARAMETER_COUNT; i++) {
        put_le16(frame + pos, progmem_read_uint16(&PARAMETER_KEYS[i]));
        pos += 2;
        if (command == PARAMETERS_WRITE_CMD) {
          put_le32(frame + pos, this->parameters_[i]);  // a 32-bit field on the wire
          pos += 4;
        }
      }
#ifdef USE_LD2410S_FACTORY_RESET
      // A reset pressed meanwhile writes its own values; a change made after the press is written after the reset
      const bool keep_dirty = this->factory_reset_pending_;
#else
      const bool keep_dirty = false;
#endif
      if (command == PARAMETERS_WRITE_CMD && !keep_dirty)
        this->parameters_dirty_ = false;  // a change from now on needs another write
      break;
    }
#endif
    default:
#ifdef USE_LD2410S_FACTORY_RESET
      if (is_threshold_write_cmd(command) && this->sequence_ == FACTORY_RESET_SEQUENCE) {
        // The gate number is the key
        const uint8_t *table = FACTORY_THRESHOLDS[threshold_table(command)];
        for (uint8_t gate = 0; gate < GATE_COUNT; gate++) {
          put_le16(frame + pos, gate);
          put_le32(frame + pos + PARAMETER_KEY_SIZE, progmem_read_byte(&table[gate]));
          pos += PARAMETER_KEY_SIZE + PARAMETER_VALUE_SIZE;
        }
        break;
      }
#endif
#ifdef USE_LD2410S_THRESHOLDS
      if (is_threshold_cmd(command)) {
        // A read asks for all gates; a write carries only the changed ones, which the module accepts
        const uint8_t table = threshold_table(command);
        const bool write = is_threshold_write_cmd(command);
        if (write)
          this->thresholds_sent_ = this->thresholds_changed_[table];
        for (uint8_t gate = 0; gate < GATE_COUNT; gate++) {
          if (write && (this->thresholds_sent_ & (1U << gate)) == 0)
            continue;
          put_le16(frame + pos, gate);
          pos += PARAMETER_KEY_SIZE;
          if (write) {
            put_le32(frame + pos, this->thresholds_[table][gate]);  // dB as a plain number
            pos += PARAMETER_VALUE_SIZE;
          }
        }
      }
#endif
      break;
  }
  put_le16(frame + HEADER_FOOTER_SIZE, pos - LONG_PAYLOAD_POS);  // payload length
  progmem_memcpy(&frame[pos], CMD_FRAME_FOOTER, sizeof(CMD_FRAME_FOOTER));
  pos += sizeof(CMD_FRAME_FOOTER);
  this->write_array(frame, pos);
  ESP_LOGVV_HEX(TAG, frame, pos, CMD_FRAME_MAX_SIZE, "> %s");
}

bool LD2410SComponent::handle_frame_(const uint8_t *frame, uint8_t len) {
  const uint8_t type = frame[0];
  const bool short_frame = type == ShortDataFrameFormat::FIRST;
  if (short_frame ? frame[len - 1] != SHORT_DATA_FRAME_FOOTER : !ld24xx::has_footer(frame, len)) {
    ESP_LOGV_HEX(TAG, frame, len, RX_BUFFER_SIZE, "Footer does not match header: %s");
    this->count_dropped_frame_();
    return false;
  }
  const uint8_t payload_pos = short_frame ? 1 : LONG_PAYLOAD_POS;
  const uint8_t *payload = &frame[payload_pos];
  const uint16_t payload_len = len - payload_pos - (short_frame ? 1 : HEADER_FOOTER_SIZE);
  if (type == ld24xx::CmdFrameFormat::FIRST) {
    return this->handle_command_ack_(payload, payload_len);
  }
  if (!this->handle_data_frame_(payload, payload_len, type == ld24xx::DataFrameFormat::FIRST)) {
    this->count_dropped_frame_();
    return false;
  }
  this->last_frame_at_ = App.get_loop_component_start_time();
  this->dropped_frames_ = 0;
  this->error_text_logged_ = false;
  return true;
}

bool LD2410SComponent::handle_data_frame_(const uint8_t *payload, uint16_t len, bool standard) {
  // Short frames carry [state][distance low][distance high]; standard frames put a type byte first, and the
  // module sends them before the init sequence switches it to minimal output, and as calibration progress (type 3)
  const uint8_t *data = payload;
  bool engineering = false;
  if (standard) {
#ifdef USE_LD2410S_CALIBRATION
    if (len >= 3 && payload[0] == DATA_TYPE_CALIBRATION) {
      const uint16_t progress = encode_uint16(payload[2], payload[1]);
      if (progress > CALIBRATION_DONE) {  // line noise that kept the frame's shape
        ESP_LOGV(TAG, "Dropping calibration progress %u%%", progress);
        return false;
      }
      this->handle_calibration_progress_(progress, App.get_loop_component_start_time());
      return true;
    }
#endif
#ifdef USE_LD2410S_STANDARD_OUTPUT
    engineering = len >= 1 && payload[0] == DATA_TYPE_ENGINEERING;
    if (engineering && len < ENGINEERING_PAYLOAD_SIZE) {
      ESP_LOGV(TAG, "Ignoring engineering frame of %u bytes", len);
      return true;
    }
#endif
    if (len < 4 || (payload[0] != DATA_TYPE_STANDARD && !engineering)) {
      if (len >= 1) {
        ESP_LOGV(TAG, "Ignoring data frame type %02X", payload[0]);
      }
      return true;
    }
    data = payload + 1;
  }
  // The detection state: the reported one, or the internal one of an engineering frame, which also shows the
  // absence check
  uint8_t states[2] = {data[0], engineering ? payload[ENGINEERING_INTERNAL_STATE_POS] : data[0]};
  for (auto &s : states) {
    if (s >= LOCKED_STATE_FIRST && s <= LOCKED_STATE_LAST)
      s -= LOCKED_STATE_FIRST;
    // States 0 and 1 mean no target, 2 and 3 a target; anything else is line noise that happened to
    // carry the header and footer bytes
    if (s > 3) {
      ESP_LOGV(TAG, "Dropping frame with impossible state %u", s);
      return false;
    }
  }
  const uint8_t state = states[0];
  if (engineering)
    data += ENGINEERING_SHIFT;
  const uint16_t distance = encode_uint16(data[2], data[1]);
#ifdef USE_LD2410S_STANDARD_OUTPUT
  // The module restarted (a power dip) and came back in minimal output; after a calibration its own end runs the init
#ifdef USE_LD2410S_CALIBRATION
  const bool scanning = this->calibrating_;
#else
  const bool scanning = false;
#endif
  // A switch to standard output not sent yet is no restart; other firmware never got the mode
  if (!standard && this->output_mode_ != OutputMode::OUTPUT_MODE_MINIMAL && !this->output_mode_pending_ &&
      this->init_done_ && this->firmware_supported_ && this->sequence_ == nullptr && !scanning &&
      App.get_loop_component_start_time() - this->output_mode_sent_at_ > OUTPUT_MODE_LOST_MS) {
    ESP_LOGD(TAG, "Module back in minimal output, setting it up again");
    this->init_done_ = false;
    this->start_sequence_(INIT_SEQUENCE, INIT_SEQUENCE_LENGTH, App.get_loop_component_start_time());
  }
  const uint8_t *target_gate = data + TARGET_GATE_POS - 1;
  this->publish_detection_(states[1], standard && (engineering || len >= TARGET_GATE_POS + 2)
                                          ? encode_uint16(target_gate[1], target_gate[0])
                                          : -1);
#ifdef USE_SENSOR
  if (engineering) {
    this->handle_energy_(&payload[ENGINEERING_ENERGY_POS], state);
    this->handle_engineering_(payload);
  } else if (standard && len >= STANDARD_PAYLOAD_SIZE) {
    this->handle_energy_(&payload[ENERGY_POS], state);
  }
#endif
#endif
  const bool target = state > 1;
#ifdef USE_LD2410S_CALIBRATION
  // The module reports presence again only after it restarted at the end of the scan, which takes a few seconds; a
  // frame sent before the scan started arrives right after the last progress report
  const uint32_t now = App.get_loop_component_start_time();
  if (this->calibrating_ && this->calibration_progress_ < CALIBRATION_DONE &&
      now - this->last_progress_at_ >= CALIBRATION_RESTART_MS) {
    ESP_LOGI(TAG, "The last calibration progress report was lost");
    this->handle_calibration_progress_(CALIBRATION_DONE, now);
  }
#endif
#ifdef USE_LD2410S_PARAMETERS
  this->target_ = target;
  if (this->presence_held_) {
    // Frames sent before the module entered configuration mode still show the old state, so only one after the
    // session confirms presence
    if (!target || this->sequence_ != nullptr)
      return true;
    this->presence_held_ = false;
  }
#endif
  this->publish_target_(target, distance);
  return true;
}

bool LD2410SComponent::handle_command_ack_(const uint8_t *payload, uint16_t len) {
  if (len < 4) {
    ESP_LOGV(TAG, "Acknowledgement too short (%u bytes)", len);
    return false;
  }
  const uint16_t command_word = encode_uint16(payload[1], payload[0]);
  const uint16_t ack = encode_uint16(payload[3], payload[2]);
  if (!this->awaiting_ack_) {
    ESP_LOGV(TAG, "Unexpected acknowledgement %04X", command_word);
    return true;
  }
  const uint16_t command = this->current_command_();
  if (command_word != (command | CMD_CONFIRMATION)) {
    // A sleeping module drops the frame that wakes it and answers as if configuration mode had been asked for;
    // this also happens in the first session after a module restart, which ends after its first acknowledgement
    // Each such resend uses up a retry, so a module that answers nothing else still ends in a restart
#ifdef USE_LD2410S_FACTORY_RESET
    // The module left configuration mode in the middle of the reset; it starts again from the first write, in a new
    // session, so the module never keeps a mix of old and factory values
    if (command_word == (CONFIG_MODE_START_CMD | CMD_CONFIRMATION) && this->sequence_ == FACTORY_RESET_SEQUENCE &&
        this->step_ != 0) {
      ESP_LOGW(TAG, "Factory reset interrupted at command %04X, starting it again", command);
      this->start_factory_reset_(App.get_loop_component_start_time() + COMMAND_GAP_MS);
      return true;
    }
#endif
    if (command_word == (CONFIG_MODE_START_CMD | CMD_CONFIRMATION) && this->step_timeouts_ < STEP_MAX_TIMEOUTS) {
      ESP_LOGD(TAG, "Module woke up, resending command %04X", command);
      this->step_timeouts_++;
      this->awaiting_ack_ = false;  // sent again after the pause, without waiting for the timeout
      this->next_send_at_ = App.get_loop_component_start_time() + COMMAND_GAP_MS;
      return true;
    }
    ESP_LOGV(TAG, "Unexpected acknowledgement %04X", command_word);
    return true;
  }
#ifdef USE_LD2410S_PARAMETERS
#if defined(USE_LD2410S_FACTORY_RESET) || defined(USE_LD2410S_THRESHOLDS)
  const bool write = command == PARAMETERS_WRITE_CMD || is_threshold_write_cmd(command);
#else
  const bool write = command == PARAMETERS_WRITE_CMD;
#endif
  if (ack != 0 && write) {
    // Resending the same values would be rejected again; read the module's own values back, which republishes
    // them. The init leaves configuration mode at its end: the module would miss a command sent right away,
    // within the pause it takes after every acknowledgement. A factory reset runs again after it.
    ESP_LOGW(TAG, "Module rejected the values of command %04X, ack %04X", command, ack);
    this->restart_init_(App.get_loop_component_start_time() + COMMAND_GAP_MS);
    return true;
  }
#endif
  if (ack != 0) {
    // Leave the command pending so the timeout resends it
    ESP_LOGW(TAG, "Module rejected command %04X, ack %04X", command, ack);
    return true;
  }
  // A short answer leaves the read pending the same way, so init cannot finish without the values
#ifdef USE_LD2410S_PARAMETERS
  if (command == PARAMETERS_READ_CMD && !this->handle_parameters_(&payload[4], len - 4))
    return false;
#endif
  if (command == VERSION_READ_CMD && !this->handle_version_(&payload[4], len - 4))
    return false;
#ifdef USE_LD2410S_SERIAL_NUMBER
  if (command == SERIAL_NUMBER_READ_CMD && !this->handle_serial_number_(&payload[4], len - 4))
    return false;
#endif
#ifdef USE_LD2410S_STANDARD_OUTPUT
  if (command == OUTPUT_MODE_SWITCH_CMD)
    this->output_mode_sent_at_ = App.get_loop_component_start_time();
#endif
#ifdef USE_LD2410S_THRESHOLDS
  if (is_threshold_write_cmd(command)) {
    // A factory reset writes its own table; the gates changed meanwhile are still to be written
#ifdef USE_LD2410S_FACTORY_RESET
    const bool factory = this->sequence_ == FACTORY_RESET_SEQUENCE;
#else
    const bool factory = false;
#endif
    if (!factory) {
      this->thresholds_changed_[threshold_table(command)] &= ~this->thresholds_sent_;
    }
  } else if (is_threshold_cmd(command) && !this->handle_thresholds_(threshold_table(command), &payload[4], len - 4)) {
    return false;
  }
#endif
  this->next_step_(App.get_loop_component_start_time());
  return true;
}

void LD2410SComponent::next_step_(uint32_t now) {
  this->awaiting_ack_ = false;
  this->step_timeouts_ = 0;
  this->next_send_at_ = now + COMMAND_GAP_MS;
  if (++this->step_ < this->sequence_len_) {
    return;
  }
  const bool was_init = this->sequence_ == INIT_SEQUENCE;
#ifdef USE_LD2410S_CALIBRATION_START
  if (this->sequence_ == CALIBRATION_SEQUENCE)
    this->handle_calibration_progress_(0, now);  // the scan started with the end of configuration mode
#endif
#ifdef USE_LD2410S_FACTORY_RESET
  if (this->sequence_ == FACTORY_RESET_SEQUENCE) {
    ESP_LOGI(TAG, "Factory settings written");
    this->factory_reset_pending_ = false;
  }
#endif
  this->sequence_ = nullptr;
  this->last_frame_at_ = now;
  if (was_init) {
    ESP_LOGD(TAG, "Setup done");
    this->init_done_ = true;
#if defined(USE_LD2410S_CALIBRATION) && defined(USE_BINARY_SENSOR)
    PUBLISH_STATE(this->calibration_running_binary_sensor_, false);
#endif
    this->failed_inits_ = 0;
    this->status_clear_error();
    this->status_clear_warning();
  }
}

#ifdef USE_LD2410S_PARAMETERS
// The answer lists the parameter values in key order, 32 bits each; returns false when it is cut short
bool LD2410SComponent::handle_parameters_(const uint8_t *values, uint16_t len) {
  if (len < PARAMETER_COUNT * PARAMETER_VALUE_SIZE) {
    ESP_LOGW(TAG, "Parameter answer too short (%u bytes)", len);
    return false;
  }
  // Every parameter must fit the low byte of its little-endian value; otherwise nothing is stored or
  // published and writes stay refused, so a cut-down value is never shown or sent back
  for (uint8_t i = 0; i < PARAMETER_COUNT; i++) {
    const uint8_t *v = &values[i * PARAMETER_VALUE_SIZE];
    if ((v[1] | v[2] | v[3]) != 0) {
      ESP_LOGW(TAG, "Parameter %u out of range: %" PRIu32 ", changes stay disabled", i,
               encode_uint32(v[3], v[2], v[1], v[0]));
      this->parameters_known_ = false;
#ifdef USE_NUMBER
      this->unpublish_numbers_();  // a value a number showed before the module answered is not confirmed
#endif
      return true;
    }
  }
  // A change made after the write went out is not in this answer; it is kept for the next write
  if (this->parameters_dirty_)
    return true;
#ifdef USE_LD2410S_FACTORY_RESET
  // A reset pressed during another session keeps its values until its own read; after a rejected attempt the
  // module's values are shown and the reset runs again
  if (this->factory_reset_pending_ && this->factory_reset_attempts_ == 0)
    return true;
#endif
  for (uint8_t i = 0; i < PARAMETER_COUNT; i++) {
    this->parameters_[i] = values[i * PARAMETER_VALUE_SIZE];
  }
  this->parameters_known_ = true;
  this->publish_parameters_();
  ESP_LOGD(TAG, "Parameters: gates %u to %u, no delay %u s, frequencies %u/%u dHz, response speed %u",
           this->parameters_[0], this->parameters_[1], this->parameters_[2], this->parameters_[3], this->parameters_[4],
           this->parameters_[5]);
#ifdef USE_LD2410S_WAKE_UP_EXTENSION
  ESP_LOGD(TAG, "Wake-up range extension %u gates",
           this->parameters_[static_cast<uint8_t>(Parameter::PARAMETER_WAKE_UP_RANGE_EXTENSION)]);
#endif
  return true;
}
#endif

// Returns false when the answer is cut short
bool LD2410SComponent::handle_version_(const uint8_t *values, uint16_t len) {
  if (len < VERSION_SIZE) {
    ESP_LOGW(TAG, "Version answer too short (%u bytes)", len);
    return false;
  }
  const uint8_t *v = &values[VERSION_TYPE_SIZE];
  uint16_t firmware[3];
  for (uint8_t i = 0; i < 3; i++) {
    firmware[i] = encode_uint16(v[i * 2 + 1], v[i * 2]);
  }
  char version[18];
  snprintf(version, sizeof(version), "%u.%u.%u", firmware[0], firmware[1], firmware[2]);
  ESP_LOGD(TAG, "Firmware %s", version);
  uint16_t supported[3];
  progmem_memcpy(supported, SUPPORTED_FIRMWARE, sizeof(supported));
  this->firmware_supported_ = memcmp(firmware, supported, sizeof(firmware)) == 0;
  if (!this->firmware_supported_) {
    ESP_LOGW(TAG, "Firmware %s is not 1.1.1, no command other than leaving configuration mode is sent", version);
#if defined(USE_NUMBER) && defined(USE_LD2410S_PARAMETERS)
    // The parameters are not read on this firmware, so values shown for an earlier module would stay forever
    this->unpublish_numbers_();
#endif
  }
#ifdef USE_LD2410S_VERSION
  PUBLISH_STATE(this->version_text_sensor_, version);
#endif
  return true;
}

void LD2410SComponent::check_error_text_(uint8_t c) {
  // Bytes inside a frame break the run; the reader holds no partial frame while it looks for a header.
  // shortcut: text that follows a frame cut short is taken into that frame and missed; counting frame bytes too would
  // let energy values match by chance. Upgrade if the module is seen stopping in the middle of a frame.
  this->error_text_ = this->reader_.length() == 0 ? (this->error_text_ << 8) | c : 0;
  if (this->error_text_logged_)
    return;
  for (uint8_t i = 0; i < ERROR_TEXT_COUNT; i++) {
    uint32_t start;
    progmem_memcpy(&start, &ERROR_TEXT_STARTS[i], sizeof(start));
    if (start == this->error_text_) {
      ESP_LOGE(TAG, "The module stopped with \"%s\", switch its power off and on",
               LOG_STR_ARG(ErrorTextNames::get_log_str(i)));
      this->error_text_logged_ = true;  // until the next accepted data frame
      return;
    }
  }
}

#ifdef USE_LD2410S_STANDARD_OUTPUT
void LD2410SComponent::publish_detection_(uint8_t state, int32_t target_gate_distance) {
  if (this->detection_state_.next(state)) {
#ifdef USE_SENSOR
    PUBLISH_STATE(this->detection_state_sensor_, state);
#endif
#ifdef USE_TEXT_SENSOR
    PUBLISH_STATE(this->detection_state_text_sensor_, DetectionStateNames::get_progmem_str(state));
#endif
  }
#ifdef USE_SENSOR
  // Standard frames already on the way when minimal output was chosen are not shown
  if (target_gate_distance < 0 || this->output_mode_ == OutputMode::OUTPUT_MODE_MINIMAL)
    return;
  // 0 is both "no target" and "target in gate 0"; only states 2 and 3 have a target
  if (target_gate_distance > 0 || state > 1) {
    const uint32_t gate = (target_gate_distance + GATE_WIDTH_CM / 2) / GATE_WIDTH_CM;
    if (gate >= GATE_COUNT) {  // line noise that kept the frame's shape
      ESP_LOGV(TAG, "Ignoring target gate distance %" PRId32 " cm", target_gate_distance);
      return;
    }
    this->target_gate_sensor_.publish_state_if_not_dup(gate);
  } else {
    this->target_gate_sensor_.publish_state_unknown();
  }
#endif
}

#ifdef USE_SENSOR
// A raw gate energy in whole dB on the scale of the gate thresholds: the module compares
// 20 * log10(raw / 100 + 0.001) with them. Values up to 0 dB are 0.
static uint8_t energy_to_db(uint32_t raw) {
  return static_cast<uint8_t>(std::max(0L, lroundf(20.0f * log10f(raw / 100.0f + 0.001f))));
}

void LD2410SComponent::handle_engineering_(const uint8_t *payload) {
  // Engineering frames already on the way when another mode was chosen are not shown
  if (this->output_mode_ != OutputMode::OUTPUT_MODE_ENGINEERING)
    return;
  const uint32_t frames = encode_uint16(payload[ENGINEERING_HOLD_TIMER_POS + 1], payload[ENGINEERING_HOLD_TIMER_POS]);
  const uint32_t period =
      encode_uint16(payload[ENGINEERING_DISTANCE_PERIOD_POS + 1], payload[ENGINEERING_DISTANCE_PERIOD_POS]);
  this->hold_remaining_sensor_.publish_state_if_not_dup((frames * period + PERIOD_TICKS_PER_S / 2) /
                                                        PERIOD_TICKS_PER_S);
  const uint32_t length = ABSENCE_CHECK_FRAMES_PER_UNIT * encode_uint16(payload[ENGINEERING_ABSENCE_LENGTH_POS + 1],
                                                                        payload[ENGINEERING_ABSENCE_LENGTH_POS]);
  const uint32_t counter =
      encode_uint16(payload[ENGINEERING_ABSENCE_COUNTER_POS + 1], payload[ENGINEERING_ABSENCE_COUNTER_POS]);
  if (length != 0)  // the module keeps it at 1 or more; 0 is line noise
    this->absence_check_progress_sensor_.publish_state_if_not_dup(std::min<uint32_t>(counter * 100 / length, 100));
}

void LD2410SComponent::handle_energy_(const uint8_t *values, uint8_t state) {
  // Standard frames already on the way when minimal output was chosen are not shown
  if (this->output_mode_ == OutputMode::OUTPUT_MODE_MINIMAL)
    return;
  // In state 2 the module sends the last frame again between measurements; a repeat is no new reading. In the other
  // states every frame is a measurement, so a gate that stays at 0 still reaches unknown
  if (state == 2 && memcmp(values, this->energy_last_frame_, sizeof(this->energy_last_frame_)) == 0)
    return;
  memcpy(this->energy_last_frame_, values, sizeof(this->energy_last_frame_));
  for (uint8_t gate = 0; gate < GATE_COUNT; gate++) {
    auto &energy_sensor = this->energy_sensors_[gate];
    if (!energy_sensor.has_sensor())
      continue;
    const uint8_t *v = &values[gate * 4];
    const uint32_t raw = encode_uint32(v[3], v[2], v[1], v[0]);
    // A raw 0 is a signal cancelled out: once after every state change, or for good on a gate that never detects
    if (raw == 0) {
      if (this->energy_zero_frames_[gate] < ENERGY_ZERO_FRAMES) {
        this->energy_zero_frames_[gate]++;
        if (this->energy_zero_frames_[gate] == ENERGY_ZERO_FRAMES)
          energy_sensor.publish_state_unknown();
      }
      continue;
    }
    this->energy_zero_frames_[gate] = 0;
    // A reading too weak to show as more than 0 dB is not shown
    const uint8_t db = energy_to_db(raw);
    if (db != 0)
      energy_sensor.publish_state_if_not_dup(db);
  }
}
#endif
#endif

#ifdef USE_LD2410S_THRESHOLDS
void LD2410SComponent::control_threshold(number::Number *number, float value) {
  for (uint8_t table = 0; table < THRESHOLD_COUNT; table++) {
    for (uint8_t gate = 0; gate < GATE_COUNT; gate++) {
      if (this->threshold_numbers_[table][gate] != number)
        continue;
      // A refusal shows unknown, so Home Assistant drops the value it showed; the table is not known then
      if (this->init_done_ && !this->firmware_supported_) {
        ESP_LOGW(TAG, "Settings are only changed on firmware 1.1.1");
        number->publish_state(NAN);
        return;
      }
      // The value shown must be the module's own before it can be changed
      if (!this->init_done_ || (this->thresholds_known_ & (1U << table)) == 0) {
        ESP_LOGW(TAG, "Thresholds not read yet, or one was out of range; change ignored");
        number->publish_state(NAN);
        return;
      }
      const uint8_t db = lroundf(value);  // the schema keeps it within a byte
      if (db == this->thresholds_[table][gate]) {
        number->publish_state(db);  // nothing to write
        return;
      }
#ifdef USE_LD2410S_CALIBRATION
      // The scan writes new thresholds and the init reads them afterwards
      if (this->scanning_()) {
        ESP_LOGW(TAG, "Threshold change ignored while the calibration runs");
        this->publish_thresholds_(table);
        return;
      }
#endif
      this->thresholds_[table][gate] = db;
      this->thresholds_changed_[table] |= 1U << gate;
      this->thresholds_changed_at_ = App.get_loop_component_start_time();
      // A write of this table already sent carries the old value, so its acknowledgement must not clear the gate
      if (this->sequence_ != nullptr && this->current_command_() == THRESHOLD_FIRST_WRITE_CMD + 2 * table)
        this->thresholds_sent_ &= ~(1U << gate);
      number->publish_state(this->thresholds_[table][gate]);
      return;
    }
  }
}

// The answer lists the 16 gate values, 32 bits each
bool LD2410SComponent::handle_thresholds_(uint8_t table, const uint8_t *values, uint16_t len) {
  if (len < GATE_COUNT * PARAMETER_VALUE_SIZE) {
    ESP_LOGW(TAG, "Threshold answer too short (%u bytes)", len);
    return false;
  }
  // Like the parameters, a value that does not fit a byte disables changes of the table
  for (uint8_t gate = 0; gate < GATE_COUNT; gate++) {
    const uint8_t *v = &values[gate * PARAMETER_VALUE_SIZE];
    if ((v[1] | v[2] | v[3]) != 0) {
      ESP_LOGW(TAG, "Threshold of gate %u out of range: %" PRIu32 ", changes stay disabled", gate,
               encode_uint32(v[3], v[2], v[1], v[0]));
      this->thresholds_known_ &= ~(1U << table);
      this->thresholds_changed_[table] = 0;  // a change still waiting would be written to a table not known
      // A value a number showed before is not confirmed
      for (auto *number : this->threshold_numbers_[table]) {
        PUBLISH_STATE(number, NAN);
      }
      return true;
    }
  }
  char text[GATE_COUNT * 4 + 1];
  size_t pos = 0;
  // A gate changed after this read was sent keeps the new value, which the next write sends
  const uint16_t changed = this->thresholds_changed_[table];
  for (uint8_t gate = 0; gate < GATE_COUNT; gate++) {
    const uint8_t value = values[gate * PARAMETER_VALUE_SIZE];
    if ((changed & (1U << gate)) == 0)
      this->thresholds_[table][gate] = value;
    pos += snprintf(text + pos, sizeof(text) - pos, " %u", value);
  }
  ESP_LOGD(TAG, "%s thresholds:%s", LOG_STR_ARG(ThresholdNames::get_log_str(table)), text);
  this->thresholds_known_ |= 1U << table;
  this->publish_thresholds_(table);
  return true;
}

void LD2410SComponent::publish_thresholds_(uint8_t table) {
  for (uint8_t gate = 0; gate < GATE_COUNT; gate++) {
    PUBLISH_STATE(this->threshold_numbers_[table][gate], this->thresholds_[table][gate]);
  }
}
#endif

#ifdef USE_LD2410S_SERIAL_NUMBER
// The answer is a 16-bit length and up to 32 bytes; a module with an empty serial number page reports "ICL_LP"
bool LD2410SComponent::handle_serial_number_(const uint8_t *values, uint16_t len) {
  if (len < 2) {
    ESP_LOGW(TAG, "Serial number answer too short (%u bytes)", len);
    return false;
  }
  const uint16_t length = encode_uint16(values[1], values[0]);
  if (length > SERIAL_NUMBER_MAX_LENGTH) {
    ESP_LOGW(TAG, "Serial number length %u out of range", length);
    return true;
  }
  if (len < 2 + length) {
    ESP_LOGW(TAG, "Serial number answer too short (%u bytes)", len);
    return false;
  }
  // The trailing zero bytes of a short serial number end the text, and so does any byte that is not printable
  char serial[SERIAL_NUMBER_MAX_LENGTH + 1];
  uint16_t end = 0;
  while (end < length && values[2 + end] >= 0x20 && values[2 + end] <= 0x7E) {
    serial[end] = static_cast<char>(values[2 + end]);
    end++;
  }
  serial[end] = '\0';
  ESP_LOGD(TAG, "Serial number %s", serial);
  PUBLISH_STATE(this->serial_number_text_sensor_, serial);
  return true;
}
#endif

void LD2410SComponent::publish_target_(bool target, uint16_t distance) {
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->has_target_binary_sensor_, target);
#endif
#ifdef USE_SENSOR
  // The module keeps reporting the last distance after the target left
  SAFE_PUBLISH_SENSOR(this->distance_sensor_, target ? distance : 0);
#endif
}

#if defined(USE_NUMBER) && defined(USE_LD2410S_PARAMETERS)
void LD2410SComponent::unpublish_numbers_() {
  for (auto *number : this->numbers_) {
    PUBLISH_STATE(number, NAN);
  }
}
#endif

#ifdef USE_LD2410S_PARAMETERS
void LD2410SComponent::publish_parameters_() {
#ifdef USE_NUMBER
  for (uint8_t i = 0; i < PARAMETER_COUNT; i++) {
    PUBLISH_STATE(this->numbers_[i], parameter_to_number(i, this->parameters_[i]));
  }
#endif
#ifdef USE_SELECT
  if (this->response_speed_select_ != nullptr) {
    const uint8_t speed = this->parameters_[static_cast<uint8_t>(Parameter::PARAMETER_RESPONSE_SPEED)];
    for (uint8_t i = 0; i < RESPONSE_SPEED_COUNT; i++) {
      if (progmem_read_byte(&RESPONSE_SPEEDS[i]) == speed) {
        this->response_speed_select_->publish_state(i);
        return;
      }
    }
    ESP_LOGV(TAG, "Unknown response speed %u", speed);
  }
#endif
}
#endif

}  // namespace esphome::ld2410s
