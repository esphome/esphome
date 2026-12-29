#include "gree.h"

#include <algorithm>
#include <cmath>
#include "esphome/components/remote_base/remote_base.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::gree {

ESPHOME_LOG_TAG(TAG, "gree.climate");

static constexpr remote_base::BitTimings GREE_BIT_TIMINGS{
    .bit_mark = GREE_BIT_MARK, .one_space = GREE_ONE_SPACE, .zero_space = GREE_ZERO_SPACE};

// Timings write_frame() and write_ifeel_report() produce
static constexpr uint16_t GREE_FRAME_TIMINGS = 139;
static constexpr uint16_t GREE_REPORT_TIMINGS = 35;

static constexpr uint8_t GREE_SWING_AUTO_MASK = 0x40;
#if defined(USE_GREE_RECEIVER) || defined(USE_GREE_SELECT)
static constexpr uint16_t VERTICAL_SWING_MODE_MASK = (1u << GREE_VDIR_SWING) | (1u << GREE_VDIR_SWING_DOWN) |
                                                     (1u << GREE_VDIR_SWING_MIDDLE) | (1u << GREE_VDIR_SWING_UP);

static constexpr bool is_vertical_swing_mode(uint8_t position) {
  return position < 16 && (VERTICAL_SWING_MODE_MASK & (1u << position)) != 0;
}

static constexpr bool is_horizontal_swing_mode(uint8_t position) {
  return position == GREE_HDIR_SWING || position == GREE_HDIR_SWING_OUTWARD;
}
#endif
#ifdef USE_GREE_SELECT
// Random 32-bit version; changing it invalidates saved vane positions
static constexpr uint32_t SWING_RESTORE_VERSION = 0x5A3F1C92UL;
static constexpr uint16_t HORIZONTAL_FIXED_MASK =
    (1u << GREE_HDIR_MANUAL) | (1u << GREE_HDIR_LEFT) | (1u << GREE_HDIR_MLEFT) | (1u << GREE_HDIR_MIDDLE) |
    (1u << GREE_HDIR_MRIGHT) | (1u << GREE_HDIR_RIGHT) | (1u << GREE_HDIR_LEFT_RIGHT);

static constexpr bool is_valid_horizontal_fixed(uint8_t position) {
  return position < 16 && (HORIZONTAL_FIXED_MASK & (1u << position)) != 0;
}
#endif
#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8_FAMILY)
// The fixed message YAW1F sends second and YAA1FB8/YAG1FB3 third: 00 00 00 A0 | 00 00 00 A0.
static constexpr uint8_t GREE_FIXED_FOLLOWUP_BYTE = 0xA0;
#endif

#ifdef USE_GREE_YAA1FB8_FAMILY
// Bits the YAA1FB8/YAG1FB3 remote always sets in byte 5 of the command
static constexpr uint8_t GREE_YAA1FB8_BYTE5 = 0xC0;
// High nibble of byte 3 in the YAA1FB8/YAG1FB3 second message; the command has 0x50 there
static constexpr uint8_t GREE_YAA1FB8_SECOND_MARKER = 0x70;

// YAA1FB8/YAG1FB3 fan speeds by number: auto, then 1 (slowest) to 5. The command caps the speed at 3; the second
// message holds the full speed.
static constexpr uint8_t YAA1FB8_FAN_SPEEDS[] PROGMEM = {
    climate::CLIMATE_FAN_AUTO,   climate::CLIMATE_FAN_QUIET,  climate::CLIMATE_FAN_LOW,
    climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_FAN_MIDDLE, climate::CLIMATE_FAN_HIGH,
};
static constexpr uint8_t YAA1FB8_FAN_SPEED_COUNT = sizeof(YAA1FB8_FAN_SPEEDS);

static uint8_t yaa1fb8_fan_speed(climate::ClimateFanMode fan_mode) {
  for (uint8_t speed = 1; speed < YAA1FB8_FAN_SPEED_COUNT; speed++) {
    if (progmem_read_byte(&YAA1FB8_FAN_SPEEDS[speed]) == fan_mode)
      return speed;
  }
  return 0;
}

static uint8_t yaa1fb8_command_fan(uint8_t speed) { return std::min<uint8_t>(speed, 3) << 4; }

#ifdef USE_GREE_RECEIVER
static climate::ClimateFanMode yaa1fb8_fan_mode(uint8_t speed) {
  return static_cast<climate::ClimateFanMode>(progmem_read_byte(&YAA1FB8_FAN_SPEEDS[speed]));
}

static bool is_yaa1fb8_second(const GreeState &state) { return (state[3] & 0xF0) == GREE_YAA1FB8_SECOND_MARKER; }
#endif
#endif  // USE_GREE_YAA1FB8_FAMILY

// The mode, fan and feature mappings use if-else: a switch becomes a lookup table in RAM on ESP8266.
static constexpr uint8_t supported_feature_mask(Model model) {
  if (model == GREE_YB1FA)
    return GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN;
  if (model == GREE_YX1FF)
    return GREE_MODE_BIT_LIGHT;
  if (model == GREE_GENERIC || model == GREE_YAG || model == GREE_YAW1F)
    return 0;
  return GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_HEALTH | GREE_MODE_BIT_XFAN;
}

static constexpr uint8_t default_feature_bits(Model model) {
  return supported_feature_mask(model) & GREE_MODE_BIT_LIGHT;
}

// YAA1FB8 and YAG1FB3 send a command, a second message with the exact fan speed and a fixed third message
static constexpr bool is_yaa1fb8_family(Model model) { return model == GREE_YAA1FB8 || model == GREE_YAG1FB3; }

static constexpr bool has_sleep_preset(Model model) {
  return model == GREE_YX1FF || model == GREE_YAC1FB9 || model == GREE_YAA1FB8;
}

#ifdef USE_GREE_FAHRENHEIT
uint8_t fahrenheit_half_steps(float target_celsius) {
  if (!std::isfinite(target_celsius)) {
    return 0;
  }
  // Whole degrees shown at k = 0 and at the top of the range
  static constexpr int MIN_F = static_cast<int>(celsius_to_fahrenheit(GREE_TEMP_MIN));
  static constexpr int MAX_F = static_cast<int>(celsius_to_fahrenheit(GREE_TEMP_MAX));
  const int desired_f = static_cast<int>(roundf(clamp<float>(celsius_to_fahrenheit(target_celsius), MIN_F, MAX_F)));
  // The display at k is (10 * 32 + 18 * GREE_TEMP_MIN + 9 * k) / 10; pick the smallest k that reaches desired_f
  const int tenths_above_min = 10 * desired_f - (10 * 32 + 18 * GREE_TEMP_MIN);
  return static_cast<uint8_t>((tenths_above_min + 8) / 9);
}
#endif

struct GreeFrameSpaces {
  uint32_t header;
  uint32_t message;
};

static GreeFrameSpaces frame_spaces(Model model) {
  if (model == GREE_YAC1FB9 || model == GREE_YAW1F || is_yaa1fb8_family(model))
    return {GREE_YAC1FB9_HEADER_SPACE, GREE_YAC1FB9_MESSAGE_SPACE};
  return {GREE_HEADER_SPACE, GREE_MESSAGE_SPACE};
}

static void write_frame(remote_base::RemoteTransmitData *data, const GreeState &frame, const GreeFrameSpaces &spaces) {
  data->item(GREE_HEADER_MARK, spaces.header);
  data->item_bytes<GREE_BIT_TIMINGS>(frame.data(), 4);
  // Fixed 010 between the two halves, then the message gap
  data->item(GREE_BIT_MARK, GREE_ZERO_SPACE);
  data->item(GREE_BIT_MARK, GREE_ONE_SPACE);
  data->item(GREE_BIT_MARK, GREE_ZERO_SPACE);
  data->item(GREE_BIT_MARK, spaces.message);
  data->item_bytes<GREE_BIT_TIMINGS>(frame.data() + 4, 4);
  data->mark(GREE_BIT_MARK);
}

#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8_FAMILY)
static void write_fixed_followup(remote_base::RemoteTransmitData *data, const GreeFrameSpaces &spaces,
                                 uint8_t low_temp_byte) {
  GreeState followup{};
  followup[2] = low_temp_byte;
  followup[3] = followup[7] = GREE_FIXED_FOLLOWUP_BYTE;
  data->space(GREE_FOLLOWUP_SPACE);
  write_frame(data, followup, spaces);
}
#endif

#ifdef USE_GREE_YAA1FB8_FAMILY
static void write_ifeel_report(remote_base::RemoteTransmitData *data, uint8_t temperature) {
  const uint8_t report[2] = {temperature, GREE_IFEEL_REPORT_MARKER};
  data->item(GREE_YAC_HEADER_MARK, GREE_YAC_HEADER_SPACE);
  data->item_bytes<GREE_BIT_TIMINGS>(report, sizeof(report));
  data->mark(GREE_BIT_MARK);
}
#endif

#ifdef USE_GREE_RECEIVER
static constexpr uint8_t GREE_MODE_MASK = 0x07;
static constexpr uint8_t GREE_POWER_MASK = 0x08;
static constexpr uint8_t GREE_FAN_MASK = 0x30;
static constexpr uint8_t GREE_SLEEP_MASK = 0x80;
static constexpr uint8_t GREE_TEMP_MASK = 0x0F;
static constexpr uint8_t GREE_TIMER_HALF_HOUR_MASK = 0x10;
static constexpr uint8_t GREE_TIMER_TENS_HOUR_MASK = 0x60;
static constexpr uint8_t GREE_TIMER_HOURS_MASK = 0x0F;
static constexpr uint8_t GREE_BYTE5_FIXED_MASK = 0xB8;
static constexpr uint8_t GREE_BYTE5_FIXED_VALUE = 0x20;

// YAG1FB3 frames carry fan step 1 in DRY; a receiver keeps the fan speed chosen before, as transmit_state() does.
// Reads the frame's mode bits, which a power-off frame keeps; the second message repeats byte 0 of the command.
static constexpr bool keeps_fan_mode(Model model, const GreeState &state) {
  return model == GREE_YAG1FB3 && (state[0] & GREE_MODE_MASK) == GREE_MODE_DRY;
}

static bool read_frame(remote_base::RemoteReceiveData &data, GreeState &frame, const GreeFrameSpaces &spaces) {
  return data.expect_item(GREE_HEADER_MARK, spaces.header) && data.expect_bytes<GREE_BIT_TIMINGS>(frame.data(), 4) &&
         data.expect_item(GREE_BIT_MARK, GREE_ZERO_SPACE) && data.expect_item(GREE_BIT_MARK, GREE_ONE_SPACE) &&
         data.expect_item(GREE_BIT_MARK, GREE_ZERO_SPACE) && data.expect_item(GREE_BIT_MARK, spaces.message) &&
         data.expect_bytes<GREE_BIT_TIMINGS>(frame.data() + 4, 4) && data.expect_mark(GREE_BIT_MARK);
}

#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8_FAMILY)
// The fixed message. YAG1FB3 may carry a low target temperature in the high nibble of byte 2; the other models
// accept that form too, so a YAG1FB3 remote heard on a shared receiver does not read as a command.
// Not inlined: decode() and decode_legacy() both call it, and two copies cost flash.
static bool __attribute__((noinline)) is_fixed_followup(const GreeState &state) {
  return state[3] == GREE_FIXED_FOLLOWUP_BYTE && state[7] == GREE_FIXED_FOLLOWUP_BYTE &&
         (state[0] | state[1] | low_nibble(state[2]) | state[4] | state[5] | state[6]) == 0;
}
#endif

// YAC sends a 0x70 follow-up frame and YAW1F, YAA1FB8 and YAG1FB3 a fixed/third message; none carries climate state.
// GreeClimate reads the YAA1FB8/YAG1FB3 0x70 message for fan speed and the YAG1FB3 third message for low temp first.
static bool is_auxiliary_frame(Model model, const GreeState &state) {
#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8_FAMILY)
  if ((model == GREE_YAW1F || is_yaa1fb8_family(model)) && is_fixed_followup(state))
    return true;
#endif
#ifdef USE_GREE_YAA1FB8_FAMILY
  if (is_yaa1fb8_family(model) && is_yaa1fb8_second(state))
    return true;
#endif
  return model == GREE_YAC && (state[3] & 0xF0) == 0x70;
}

static bool is_valid_timer(const GreeState &state) {
  const uint8_t timer_hours = state[2] & GREE_TIMER_HOURS_MASK;
  const uint8_t timer_tens_hours = (state[1] & GREE_TIMER_TENS_HOUR_MASK) >> 5;
  const bool timer_half_hour = state[1] & GREE_TIMER_HALF_HOUR_MASK;

  if (timer_hours > 9 || timer_tens_hours > 2)
    return false;
  if (timer_tens_hours < 2)
    return true;
  return timer_hours < 4 || (timer_hours == 4 && !timer_half_hour);
}

static bool is_valid_vertical_swing(bool automatic, uint8_t position) {
  if (automatic)
    return is_vertical_swing_mode(position);
  return position == GREE_VDIR_MANUAL || (position >= GREE_VDIR_UP && position <= GREE_VDIR_DOWN);
}

static bool is_valid_swing(Model model, const GreeState &state) {
  const bool automatic = state[0] & GREE_SWING_AUTO_MASK;
  const uint8_t vertical = state[4] & 0x0F;
  const uint8_t horizontal = state[4] >> 4;

  if (!is_valid_vertical_swing(automatic, vertical))
    return false;
  if (model == GREE_YX1FF)
    return horizontal == (automatic ? GREE_HDIR_SWING : GREE_HDIR_MANUAL);
  return horizontal == GREE_HDIR_MANUAL;
}

static climate::ClimateMode decode_operation_mode(uint8_t mode) {
  if (mode == GREE_MODE_COOL)
    return climate::CLIMATE_MODE_COOL;
  if (mode == GREE_MODE_DRY)
    return climate::CLIMATE_MODE_DRY;
  if (mode == GREE_MODE_FAN)
    return climate::CLIMATE_MODE_FAN_ONLY;
  if (mode == GREE_MODE_HEAT)
    return climate::CLIMATE_MODE_HEAT;
  return climate::CLIMATE_MODE_HEAT_COOL;
}

// Use if-else rather than lookup tables to avoid RAM usage on ESP8266.
static climate::ClimateFanMode decode_fan_mode(Model model, uint8_t fan) {
  if (fan == GREE_FAN_AUTO)
    return climate::CLIMATE_FAN_AUTO;
#ifdef USE_GREE_YAA1FB8_FAMILY
  // Speeds 3 to 5 all read as 3 here; the second message that follows gives the exact speed.
  if (is_yaa1fb8_family(model))
    return yaa1fb8_fan_mode(fan >> 4);
#endif
  if (model == GREE_YX1FF) {
    if (fan == GREE_FAN_1)
      return climate::CLIMATE_FAN_QUIET;
    if (fan == GREE_FAN_2)
      return climate::CLIMATE_FAN_LOW;
    return climate::CLIMATE_FAN_MEDIUM;
  }
  if (fan == GREE_FAN_1)
    return climate::CLIMATE_FAN_LOW;
  if (fan == GREE_FAN_2)
    return climate::CLIMATE_FAN_MEDIUM;
  return climate::CLIMATE_FAN_HIGH;
}
#endif  // USE_GREE_RECEIVER

void GreeProtocol::encode(remote_base::RemoteTransmitData *data, const GreeState &state, const GreeState &second,
                          uint8_t ifeel_temperature, uint8_t low_temp_byte) const {
  const GreeFrameSpaces spaces = frame_spaces(this->model_);
  // Each message is followed by a gap, the last one by the closing space
  uint8_t messages = 1;
  if (this->model_ == GREE_YAW1F) {
    messages = 2;
  } else if (is_yaa1fb8_family(this->model_)) {
    messages = 3;
  }
  data->reserve(messages * (GREE_FRAME_TIMINGS + 1) + (ifeel_temperature != 0 ? GREE_REPORT_TIMINGS + 1 : 0));
  data->set_carrier_frequency(GREE_IR_FREQUENCY);

  write_frame(data, state, spaces);
#ifdef USE_GREE_YAA1FB8_FAMILY
  if (is_yaa1fb8_family(this->model_)) {
    data->space(GREE_FOLLOWUP_SPACE);
    write_frame(data, second, spaces);
  }
#endif
#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8_FAMILY)
  // YAW1F sends a fixed message after every command, YAA1FB8/YAG1FB3 after the second message
  if (this->model_ == GREE_YAW1F || is_yaa1fb8_family(this->model_))
    write_fixed_followup(data, spaces, low_temp_byte);
#endif
#ifdef USE_GREE_YAA1FB8_FAMILY
  if (ifeel_temperature != 0) {
    data->space(GREE_YAA1FB8_REPORT_SPACE);
    write_ifeel_report(data, ifeel_temperature);
  }
#endif
  data->space(0);
}

#ifdef USE_GREE_YAA1FB8_FAMILY
void GreeProtocol::encode_ifeel_report(remote_base::RemoteTransmitData *data, uint8_t temperature) {
  data->reserve(GREE_REPORT_TIMINGS + 1);
  data->set_carrier_frequency(GREE_IR_FREQUENCY);
  write_ifeel_report(data, temperature);
  data->space(0);
}
#endif  // USE_GREE_YAA1FB8_FAMILY

#ifdef USE_GREE_RECEIVER
optional<GreeState> GreeProtocol::decode(remote_base::RemoteReceiveData data,
                                         optional<climate::ClimateFanMode> *exact_fan, uint8_t *low_temp) const {
  const GreeFrameSpaces spaces = frame_spaces(this->model_);
  GreeState state{};
  if (!read_frame(data, state, spaces) || !GreeProtocol::valid_checksum(state))
    return {};

#ifdef USE_GREE_YAW1F
  // Depending on receiver idle settings, YAW1F's ~40 ms second message may arrive in
  // the same capture. Validate it completely; never treat it as climate state.
  if (this->model_ == GREE_YAW1F && data.is_valid(1)) {
    GreeState followup{};
    if (!data.expect_space(GREE_FOLLOWUP_SPACE) || !read_frame(data, followup, spaces) ||
        !is_fixed_followup(followup)) {
      ESP_LOGV(TAG, "YAW1F frame dropped: second message invalid");
      return {};
    }
  }
#endif

#ifdef USE_GREE_YAA1FB8_FAMILY
  // With a receiver idle longer than the 40 ms gaps, the second and third messages arrive in the same capture
  if (is_yaa1fb8_family(this->model_) && data.is_valid(1)) {
    GreeState second{};
    GreeState third{};
    const bool second_read = data.expect_space(GREE_FOLLOWUP_SPACE) && read_frame(data, second, spaces) &&
                             GreeProtocol::valid_checksum(second) &&
                             std::equal(state.begin(), state.begin() + 3, second.begin());
    const auto fan_mode = second_read ? GreeClimateCodec::decode_yaa1fb8_second(second) : nullopt;
    bool third_valid = fan_mode.has_value() && data.expect_space(GREE_FOLLOWUP_SPACE) &&
                       read_frame(data, third, spaces) && is_fixed_followup(third);
#ifdef USE_GREE_YAG1FB3
    // Only YAG1FB3 limits the low target step, so YAA1FB8 accepts the same captures in every build
    optional<uint8_t> third_temp;
    if (third_valid && this->model_ == GREE_YAG1FB3) {
      third_temp = GreeClimateCodec::decode_fixed_followup(third);
      third_valid = third_temp.has_value();
    }
#endif
    if (!third_valid) {
      ESP_LOGV(TAG, "YAA1FB8/YAG1FB3 frame dropped: second or third message invalid");
      return {};
    }
    if (exact_fan != nullptr)
      *exact_fan = fan_mode;
#ifdef USE_GREE_YAG1FB3
    if (low_temp != nullptr && third_temp.has_value())
      *low_temp = *third_temp;
#endif
  }
#endif

  // A receiver normally appends one final idle space. Reject any extra pulses.
  if (data.is_valid(1) || (data.is_valid() && data.peek() > 0)) {
    ESP_LOGV(TAG, "Frame dropped: extra pulses follow it (receiver idle may be too long)");
    return {};
  }

  return state;
}
#endif  // USE_GREE_RECEIVER

uint8_t GreeProtocol::calculate_checksum(const GreeState &state) {
  uint8_t sum = 0x0A;
  for (uint8_t pos = 0; pos < 4; pos++)
    sum += state[pos] & 0x0F;
  for (uint8_t pos = 4; pos < GREE_STATE_FRAME_SIZE - 1; pos++)
    sum += state[pos] >> 4;
  return (sum & 0x0F) << 4;
}

#ifdef USE_GREE_RECEIVER
bool GreeProtocol::valid_checksum(const GreeState &state) {
  return (state[GREE_STATE_FRAME_SIZE - 1] & 0xF0) == GreeProtocol::calculate_checksum(state);
}
#endif

GreeState GreeClimateCodec::encode(Model model, const GreeClimateData &data) {
  GreeState state{0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00};
  const bool want_vertical_swing =
      data.swing_mode == climate::CLIMATE_SWING_VERTICAL || data.swing_mode == climate::CLIMATE_SWING_BOTH;
  const bool want_horizontal_swing =
      data.swing_mode == climate::CLIMATE_SWING_HORIZONTAL || data.swing_mode == climate::CLIMATE_SWING_BOTH;
#ifdef USE_GREE_SELECT
  const uint8_t vertical_swing =
      want_vertical_swing ? (is_vertical_swing_mode(data.vertical_swing) ? data.vertical_swing : GREE_VDIR_SWING)
                          : data.vertical_swing;
  const uint8_t horizontal_swing =
      want_horizontal_swing
          ? (is_horizontal_swing_mode(data.horizontal_swing) ? data.horizontal_swing : GREE_HDIR_SWING)
          : data.horizontal_swing;
  const bool vertical_auto = want_vertical_swing || is_vertical_swing_mode(vertical_swing);
  const bool horizontal_auto = want_horizontal_swing || is_horizontal_swing_mode(horizontal_swing);
#else
  const uint8_t vertical_swing = want_vertical_swing ? GREE_VDIR_SWING : GREE_VDIR_MANUAL;
  const uint8_t horizontal_swing = want_horizontal_swing ? GREE_HDIR_SWING : GREE_HDIR_MANUAL;
  const bool vertical_auto = want_vertical_swing;
  const bool horizontal_auto = want_horizontal_swing;
#endif

  state[0] =
      GreeClimateCodec::encode_fan_mode(model, data.fan_mode) | GreeClimateCodec::encode_operation_mode(data.mode);
  const uint8_t target_temperature = clamp<uint8_t>(data.target_temperature, GREE_TEMP_MIN, GREE_TEMP_MAX);
  state[1] = target_temperature - GREE_TEMP_MIN;
  state[2] = data.feature_bits & supported_feature_mask(model);
  if (model != GREE_GENERIC)
    state[3] = 0x50;

  if (model == GREE_YAN || model == GREE_YAA1FB8)
    state[4] = vertical_swing;

  if (model == GREE_YB1FA || model == GREE_YX1FF) {
    if (data.mode != climate::CLIMATE_MODE_OFF)
      state[2] |= GREE_MODEL_A_BIT;
    if (model == GREE_YX1FF && data.fan_mode == climate::CLIMATE_FAN_HIGH)
      state[2] |= GREE_FAN_TURBO_BIT;
    if (vertical_swing == GREE_VDIR_SWING) {
      state[0] |= GREE_SWING_AUTO_MASK;
      // YX1FF repeats the automatic swing value in both nibbles, while YB1FA only uses the vertical field.
      state[4] = model == GREE_YX1FF ? GREE_YX1FF_VANE_SWING : GREE_VDIR_SWING;
    }
  }

  if (model == GREE_YAG || model == GREE_YAW1F) {
    state[2] |= 0x60;
    state[5] = model == GREE_YAW1F ? 0x80 : 0x40;
    if (vertical_auto || horizontal_auto)
      state[0] |= GREE_SWING_AUTO_MASK;
  }

  // YAC, like YAG, keeps vertical swing in the low nibble of byte 4; the byte 0 swing flag alone is not enough.
  if (model == GREE_YAC || model == GREE_YAG || model == GREE_YAW1F)
    state[4] = vertical_swing | (horizontal_swing << 4);

  if (model == GREE_YAA || model == GREE_YAC || model == GREE_YAC1FB9) {
    state[6] = 0x20;
    if (vertical_auto)
      state[0] |= GREE_SWING_AUTO_MASK;
  }

#ifdef USE_GREE_YAA1FB8_FAMILY
  if (is_yaa1fb8_family(model)) {
    state[5] = GREE_YAA1FB8_BYTE5 | (data.ifeel ? GREE_IFEEL_BIT : 0);
    if (vertical_auto)
      state[0] |= GREE_SWING_AUTO_MASK;
  }
#endif
#ifdef USE_GREE_YAG1FB3
  // YAG1FB3 also has horizontal swing, kept like YAC in byte 4
  if (model == GREE_YAG1FB3) {
    state[4] = vertical_swing | (horizontal_swing << 4);
    if (horizontal_auto)
      state[0] |= GREE_SWING_AUTO_MASK;
  }
#endif

  if (has_sleep_preset(model) && data.preset == climate::CLIMATE_PRESET_SLEEP)
    state[0] |= GREE_PRESET_SLEEP_BIT;

  if (data.fahrenheit) {
    state[3] |= GREE_FAHRENHEIT_BIT;
    if (data.half_degree)
      state[3] |= GREE_TEMP_HALF_DEGREE_BIT;
  }

  state[GREE_STATE_FRAME_SIZE - 1] = GreeProtocol::calculate_checksum(state);
#ifdef USE_GREE_YAG1FB3
  if (model == GREE_YAG1FB3 && data.mode == climate::CLIMATE_MODE_COOL && data.preset == climate::CLIMATE_PRESET_ECO)
    state[GREE_STATE_FRAME_SIZE - 1] |= GREE_ECO_BIT;
#endif
  return state;
}

#ifdef USE_GREE_YAA1FB8_FAMILY
GreeState GreeClimateCodec::encode_yaa1fb8_second(const GreeState &state, climate::ClimateFanMode fan_mode) {
  GreeState second{state[0],
                   state[1],
                   state[2],
                   static_cast<uint8_t>(GREE_YAA1FB8_SECOND_MARKER | (state[3] & 0x0F)),
                   0x00,
                   0x00,
                   static_cast<uint8_t>(yaa1fb8_fan_speed(fan_mode) << 4)};
  second[GREE_STATE_FRAME_SIZE - 1] = GreeProtocol::calculate_checksum(second);
  return second;
}
#endif

#ifdef USE_GREE_YAG1FB3
uint8_t GreeClimateCodec::encode_yag1fb3_low_temp(uint8_t target_temperature) {
  if (target_temperature >= GREE_LOW_TEMP_MIN && target_temperature < GREE_TEMP_MIN)
    return static_cast<uint8_t>((target_temperature - GREE_LOW_TEMP_MIN + 1) << 4);
  return 0x00;
}
#endif

#ifdef USE_GREE_RECEIVER
optional<GreeClimateData> GreeClimateCodec::decode(Model model, const GreeState &state) {
  if (model == GREE_YB1FA || model == GREE_YX1FF)
    return GreeClimateCodec::decode_model_a(model, state);
  return GreeClimateCodec::decode_legacy(model, state);
}

#ifdef USE_GREE_YAA1FB8_FAMILY
optional<climate::ClimateFanMode> GreeClimateCodec::decode_yaa1fb8_second(const GreeState &state) {
  const uint8_t speed = high_nibble(state[6]);
  // The fan speed must agree with the capped speed in byte 0, which repeats the command's
  if (!is_yaa1fb8_second(state) || speed >= YAA1FB8_FAN_SPEED_COUNT || (state[0] & 0x30) != yaa1fb8_command_fan(speed))
    return {};
  return yaa1fb8_fan_mode(speed);
}
#endif

#ifdef USE_GREE_YAG1FB3
optional<uint8_t> GreeClimateCodec::decode_fixed_followup(const GreeState &state) {
  if (!is_fixed_followup(state))
    return {};
  const uint8_t step = high_nibble(state[2]);
  if (step > GREE_TEMP_MIN - GREE_LOW_TEMP_MIN)
    return {};
  return step == 0 ? 0 : static_cast<uint8_t>(GREE_LOW_TEMP_MIN - 1 + step);
}
#endif
#endif  // USE_GREE_RECEIVER

uint8_t GreeClimateCodec::encode_operation_mode(climate::ClimateMode mode) {
  if (mode == climate::CLIMATE_MODE_COOL)
    return GREE_MODE_ON | GREE_MODE_COOL;
  if (mode == climate::CLIMATE_MODE_DRY)
    return GREE_MODE_ON | GREE_MODE_DRY;
  if (mode == climate::CLIMATE_MODE_HEAT)
    return GREE_MODE_ON | GREE_MODE_HEAT;
  if (mode == climate::CLIMATE_MODE_HEAT_COOL)
    return GREE_MODE_ON | GREE_MODE_AUTO;
  if (mode == climate::CLIMATE_MODE_FAN_ONLY)
    return GREE_MODE_ON | GREE_MODE_FAN;
  return GREE_MODE_OFF;
}

uint8_t GreeClimateCodec::encode_fan_mode(Model model, climate::ClimateFanMode fan_mode) {
#ifdef USE_GREE_YAA1FB8_FAMILY
  if (is_yaa1fb8_family(model))
    return yaa1fb8_command_fan(yaa1fb8_fan_speed(fan_mode));
#endif
  if (model == GREE_YX1FF) {
    if (fan_mode == climate::CLIMATE_FAN_QUIET)
      return GREE_FAN_1;
    if (fan_mode == climate::CLIMATE_FAN_LOW)
      return GREE_FAN_2;
    if (fan_mode == climate::CLIMATE_FAN_MEDIUM || fan_mode == climate::CLIMATE_FAN_HIGH)
      return GREE_FAN_3;
    return GREE_FAN_AUTO;
  }

  if (fan_mode == climate::CLIMATE_FAN_LOW)
    return GREE_FAN_1;
  if (fan_mode == climate::CLIMATE_FAN_MEDIUM)
    return GREE_FAN_2;
  if (fan_mode == climate::CLIMATE_FAN_HIGH)
    return GREE_FAN_3;
  return GREE_FAN_AUTO;
}

#ifdef USE_GREE_RECEIVER
optional<GreeClimateData> GreeClimateCodec::decode_legacy(Model model, const GreeState &state) {
  if (is_auxiliary_frame(model, state))
    return {};

  const uint8_t mode = state[0] & GREE_MODE_MASK;
  const bool power = state[0] & GREE_POWER_MASK;
  const uint8_t fan = state[0] & GREE_FAN_MASK;
  const uint8_t temperature = state[1] & GREE_TEMP_MASK;

  // Legacy GREE-branded remotes have several model and OEM variants. Decode the fields that are stable across the
  // protocol, but do not require the transmitter-side fixed bytes: physical Tadiran/Tosot/GREE remotes may populate
  // timer, display-temperature, I-Feel, WiFi, vane-position, or otherwise unused fields differently.
  if (mode > GREE_MODE_HEAT || temperature > GREE_TEMP_MAX - GREE_TEMP_MIN)
    return {};

  const uint8_t vertical = low_nibble(state[4]);
  const uint8_t horizontal = high_nibble(state[4]);
  const bool vertical_auto = is_vertical_swing_mode(vertical);
  bool swing_vertical = false;
  bool swing_horizontal = false;

  switch (model) {
    case GREE_YAG:
    case GREE_YAW1F:
    case GREE_YAC:
    case GREE_YAG1FB3:
      // On YAC1FB bit 6 does not reliably identify vertical swing; use vane fields for both axes.
      swing_vertical = vertical_auto;
      swing_horizontal = is_horizontal_swing_mode(horizontal);
      break;
    case GREE_GENERIC:
    case GREE_YAN:
    case GREE_YAA:
    case GREE_YAC1FB9:
    default:
      // ESPHome's YAN transmitter stores automatic vertical swing in byte 4, while YAA/YAC1FB9 use bit 6.
      // Accept either representation so branded remotes using the standard GREE layout are handled as well.
      swing_vertical = (state[0] & GREE_SWING_AUTO_MASK) || vertical_auto;
      break;
  }

  GreeClimateData data{
      .mode = climate::CLIMATE_MODE_OFF,
      .target_temperature = static_cast<uint8_t>(GREE_TEMP_MIN + temperature),
      .fan_mode = climate::CLIMATE_FAN_AUTO,
      .swing_mode = climate::CLIMATE_SWING_OFF,
      .preset = has_sleep_preset(model) && (state[0] & GREE_SLEEP_MASK) ? climate::CLIMATE_PRESET_SLEEP
                                                                        : climate::CLIMATE_PRESET_NONE,
      .feature_bits = static_cast<uint8_t>(state[2] & supported_feature_mask(model)),
      .fahrenheit = static_cast<bool>(state[3] & GREE_FAHRENHEIT_BIT),
      .half_degree = static_cast<bool>(state[3] & GREE_TEMP_HALF_DEGREE_BIT),
#ifdef USE_GREE_SELECT
      .vertical_swing = vertical_auto ? vertical
                                      : (swing_vertical ? GREE_VDIR_SWING
                                                        : (vertical <= GREE_VDIR_DOWN ? vertical : GREE_VDIR_MANUAL)),
      .horizontal_swing =
          swing_horizontal ? horizontal : (is_valid_horizontal_fixed(horizontal) ? horizontal : GREE_HDIR_MANUAL),
#endif
  };

  if (swing_vertical && swing_horizontal) {
    data.swing_mode = climate::CLIMATE_SWING_BOTH;
  } else if (swing_vertical) {
    data.swing_mode = climate::CLIMATE_SWING_VERTICAL;
  } else if (swing_horizontal) {
    data.swing_mode = climate::CLIMATE_SWING_HORIZONTAL;
  }

  if (power)
    data.mode = decode_operation_mode(mode);

#ifdef USE_GREE_YAG1FB3
  if (model == GREE_YAG1FB3) {
    data.preset = (power && mode == GREE_MODE_COOL && (state[7] & GREE_ECO_BIT)) ? climate::CLIMATE_PRESET_ECO
                                                                                 : climate::CLIMATE_PRESET_NONE;
  }
#endif

  data.fan_mode = decode_fan_mode(model, fan);

  return data;
}

optional<GreeClimateData> GreeClimateCodec::decode_model_a(Model model, const GreeState &state) {
  const uint8_t mode = state[0] & GREE_MODE_MASK;
  const bool power = state[0] & GREE_POWER_MASK;
  const uint8_t fan = state[0] & GREE_FAN_MASK;
  const bool swing = state[0] & GREE_SWING_AUTO_MASK;
  const bool turbo = state[2] & GREE_FAN_TURBO_BIT;
  const uint8_t temperature = state[1] & GREE_TEMP_MASK;

  // Validate fields that are not represented by Climate where possible. Supported independent feature state is
  // returned separately so the parent can synchronize its feature switches.
  if (mode > GREE_MODE_HEAT || temperature > GREE_TEMP_MAX - GREE_TEMP_MIN || !is_valid_timer(state) ||
      static_cast<bool>(state[2] & GREE_MODEL_A_BIT) != power ||
      (state[3] & ~(GREE_FAHRENHEIT_BIT | GREE_TEMP_HALF_DEGREE_BIT)) != 0x50 || !is_valid_swing(model, state) ||
      (state[5] & GREE_BYTE5_FIXED_MASK) != GREE_BYTE5_FIXED_VALUE || state[6] != 0x00 || (state[7] & 0x0F) != 0x00 ||
      (model == GREE_YX1FF && turbo && fan != GREE_FAN_3)) {
    return {};
  }

  GreeClimateData data{
      .mode = climate::CLIMATE_MODE_OFF,
      .target_temperature = static_cast<uint8_t>(GREE_TEMP_MIN + temperature),
      .fan_mode = climate::CLIMATE_FAN_AUTO,
      .swing_mode = swing ? climate::CLIMATE_SWING_VERTICAL : climate::CLIMATE_SWING_OFF,
      .preset = model == GREE_YX1FF && state[0] & GREE_SLEEP_MASK ? climate::CLIMATE_PRESET_SLEEP
                                                                  : climate::CLIMATE_PRESET_NONE,
      .feature_bits = static_cast<uint8_t>(state[2] & supported_feature_mask(model)),
      .fahrenheit = static_cast<bool>(state[3] & GREE_FAHRENHEIT_BIT),
      .half_degree = static_cast<bool>(state[3] & GREE_TEMP_HALF_DEGREE_BIT),
  };

  if (power)
    data.mode = decode_operation_mode(mode);

  data.fan_mode = turbo ? climate::CLIMATE_FAN_HIGH : decode_fan_mode(model, fan);

  return data;
}
#endif  // USE_GREE_RECEIVER

void GreeClimate::set_model(Model model) {
  if (model == GREE_YAN || model == GREE_YB1FA || model == GREE_YX1FF || model == GREE_YAA1FB8) {
    // These remotes only expose a vertical swing control.
    this->swing_modes_.erase(climate::CLIMATE_SWING_HORIZONTAL);
    this->swing_modes_.erase(climate::CLIMATE_SWING_BOTH);
  }
  if (model == GREE_YX1FF || is_yaa1fb8_family(model))
    this->fan_modes_.insert(climate::CLIMATE_FAN_QUIET);
  if (is_yaa1fb8_family(model))
    this->fan_modes_.insert(climate::CLIMATE_FAN_MIDDLE);
  if (has_sleep_preset(model)) {
    this->presets_.insert(climate::CLIMATE_PRESET_NONE);
    this->presets_.insert(climate::CLIMATE_PRESET_SLEEP);
  }
#ifdef USE_GREE_YAG1FB3
  if (model == GREE_YAG1FB3) {
    this->minimum_temperature_ = GREE_LOW_TEMP_MIN;
    this->presets_.insert(climate::CLIMATE_PRESET_NONE);
    this->presets_.insert(climate::CLIMATE_PRESET_ECO);
  }
#endif

  this->model_ = model;
  this->feature_bits_ = default_feature_bits(model);
}

void GreeClimate::set_feature_state(GreeFeature feature, bool enabled) {
  const uint8_t bit = gree_feature_bit(feature);
  if (!(supported_feature_mask(this->model_) & bit)) {
    ESP_LOGW(TAG, "GREE model %u does not support feature %u", static_cast<unsigned>(this->model_),
             static_cast<unsigned>(feature));
#ifdef USE_GREE_FEATURE_SWITCH
    this->publish_feature_state_(feature);
#endif
    return;
  }

  // YB1FA reports Turbo as effective HIGH fan. Keep the Climate and feature entities consistent when Turbo is enabled.
  const bool fan_changed = this->model_ == GREE_YB1FA && feature == GREE_FEATURE_TURBO && enabled &&
                           this->fan_mode.value_or(climate::CLIMATE_FAN_AUTO) != climate::CLIMATE_FAN_HIGH;
  if (fan_changed)
    this->fan_mode = climate::CLIMATE_FAN_HIGH;

  assign_bits(this->feature_bits_, bit, enabled);
  // Before setup(), for example from on_boot, the climate state is not restored yet; setup() then applies the
  // restored switch states, which the next change sends.
  if (this->is_ready())
    this->transmit_state();
#ifdef USE_GREE_FEATURE_SWITCH
  this->publish_feature_state_(feature);
#endif
  if (fan_changed)
    this->publish_state();
}

bool GreeClimate::get_feature_state(GreeFeature feature) const {
  return this->feature_bits_ & gree_feature_bit(feature);
}

#if defined(USE_GREE_FEATURE_SWITCH) || defined(USE_GREE_IFEEL) || defined(USE_GREE_SELECT) || defined(USE_GREE_YAG1FB3)
void GreeClimate::setup() {
  // Loaded before the switches, so saved values keep their slots on ESP8266 and RP2040
  auto restore = this->restore_state_();
#ifdef USE_GREE_FEATURE_SWITCH
  // Read before the climate publishes its restored state, which an on_state automation may transmit from. Nothing is
  // sent at boot; the restored states go out with the next frame.
  for (size_t feature = 0; feature < this->feature_switches_.size(); feature++) {
    auto *feature_switch = this->feature_switches_[feature];
    if (feature_switch == nullptr)
      continue;
    if (auto initial = feature_switch->get_initial_write_state())
      assign_bits(this->feature_bits_, gree_feature_bit(static_cast<GreeFeature>(feature)), *initial);
  }
#endif
  this->setup_(restore);
#ifdef USE_GREE_SELECT
  this->swing_pref_ = this->make_entity_preference<uint8_t>(SWING_RESTORE_VERSION);
  uint8_t saved_swing;
  if (this->swing_pref_.load(&saved_swing)) {
    const uint8_t saved_v = low_nibble(saved_swing);
    const uint8_t saved_h = high_nibble(saved_swing);
    if (this->vertical_swing_ == GREE_VDIR_MANUAL && (is_vertical_swing_mode(saved_v) || saved_v <= GREE_VDIR_DOWN))
      this->vertical_swing_ = saved_v;
    if (this->horizontal_swing_ == GREE_HDIR_MANUAL &&
        (is_horizontal_swing_mode(saved_h) || is_valid_horizontal_fixed(saved_h)))
      this->horizontal_swing_ = saved_h;
  }
  this->apply_swing_mode_(this->swing_mode);
#endif
#ifdef USE_GREE_YAG1FB3
  // A restored ECO preset is the user's choice for COOL
  this->eco_remembered_ = this->preset == climate::CLIMATE_PRESET_ECO;
#endif
#ifdef USE_GREE_IFEEL
  if (this->ifeel_interval_s_ != 0)
    this->set_interval(this->ifeel_interval_s_ * 1000U, [this]() { this->transmit_ifeel_report_(); });
#endif
#ifdef USE_GREE_FEATURE_SWITCH
  this->publish_feature_states_();
#endif
#ifdef USE_GREE_SELECT
  this->publish_swing_selects_();
#endif
}
#endif

#ifdef USE_GREE_IFEEL
void GreeClimate::dump_config() {
  climate_ir::ClimateIR::dump_config();
  if (this->ifeel_interval_s_ != 0) {
    ESP_LOGCONFIG(TAG, "  iFeel report interval: %u s", this->ifeel_interval_s_);
  }
}

uint8_t GreeClimateCodec::ifeel_report_temperature(climate::ClimateMode mode, float room_temperature) {
  // The remote stops reporting while the unit is off
  if (mode == climate::CLIMATE_MODE_OFF)
    return 0;
  if (std::isnan(room_temperature))
    return 0;
  // Clamped before rounding: lroundf() of an infinite value is unspecified
  const auto temperature =
      static_cast<uint8_t>(lroundf(clamp(room_temperature, float{GREE_IFEEL_TEMP_MIN}, float{GREE_IFEEL_TEMP_MAX})));
  ESP_LOGD(TAG, "Sending iFeel report: %u °C", temperature);
  return temperature;
}

void GreeClimate::transmit_ifeel_report_() {
  const uint8_t temperature = GreeClimateCodec::ifeel_report_temperature(this->mode, this->current_temperature);
  if (temperature == 0 && this->mode != climate::CLIMATE_MODE_OFF) {
    // Warns once, not on every interval; the unit falls back to its own sensor after about 10 minutes
    this->status_set_warning(LOG_STR("No room temperature for the iFeel report"));
    return;
  }
  // Also while off: no report is due then
  this->status_clear_warning();
  if (temperature == 0)
    return;
  auto transmit = this->transmitter_->transmit();
  GreeProtocol::encode_ifeel_report(transmit.get_data(), temperature);
  transmit.perform();
}
#endif

#ifdef USE_GREE_FEATURE_SWITCH
void GreeClimate::register_feature_switch(GreeFeature feature, switch_::Switch *feature_switch) {
  this->feature_switches_[static_cast<uint8_t>(feature)] = feature_switch;
}

void GreeClimate::publish_feature_state_(GreeFeature feature) {
  PUBLISH_STATE(this->feature_switches_[static_cast<uint8_t>(feature)], this->get_feature_state(feature));
}

void GreeClimate::publish_feature_states_() {
  for (size_t feature = 0; feature < this->feature_switches_.size(); feature++)
    this->publish_feature_state_(static_cast<GreeFeature>(feature));
}
#endif  // USE_GREE_FEATURE_SWITCH

#ifdef USE_GREE_SELECT
static constexpr uint8_t VERTICAL_SWING_VALUES[] PROGMEM = {
    GREE_VDIR_MANUAL, GREE_VDIR_SWING, GREE_VDIR_UP,       GREE_VDIR_MUP,          GREE_VDIR_MIDDLE,
    GREE_VDIR_MDOWN,  GREE_VDIR_DOWN,  GREE_VDIR_SWING_UP, GREE_VDIR_SWING_MIDDLE, GREE_VDIR_SWING_DOWN,
};
static constexpr uint8_t HORIZONTAL_SWING_VALUES[] PROGMEM = {
    GREE_HDIR_MANUAL, GREE_HDIR_SWING, GREE_HDIR_LEFT,       GREE_HDIR_MLEFT,         GREE_HDIR_MIDDLE,
    GREE_HDIR_MRIGHT, GREE_HDIR_RIGHT, GREE_HDIR_LEFT_RIGHT, GREE_HDIR_SWING_OUTWARD,
};

static void publish_swing_select(select::Select *sel, const uint8_t *table, size_t count, uint8_t value) {
  if (sel == nullptr)
    return;
  size_t index = 0;
  for (size_t i = 0; i < count; i++) {
    if (progmem_read_byte(&table[i]) == value) {
      index = i;
      break;
    }
  }
  if (sel->active_index() != index)
    sel->publish_state(index);
}

void GreeClimate::apply_swing_mode_(climate::ClimateSwingMode swing_mode) {
  const bool v_auto = swing_mode == climate::CLIMATE_SWING_VERTICAL || swing_mode == climate::CLIMATE_SWING_BOTH;
  const bool h_auto = swing_mode == climate::CLIMATE_SWING_HORIZONTAL || swing_mode == climate::CLIMATE_SWING_BOTH;
  if (v_auto) {
    if (!is_vertical_swing_mode(this->vertical_swing_))
      this->vertical_swing_ = GREE_VDIR_SWING;
  } else if (is_vertical_swing_mode(this->vertical_swing_)) {
    this->vertical_swing_ = GREE_VDIR_MANUAL;
  }
  if (h_auto) {
    if (!is_horizontal_swing_mode(this->horizontal_swing_))
      this->horizontal_swing_ = GREE_HDIR_SWING;
  } else if (is_horizontal_swing_mode(this->horizontal_swing_)) {
    this->horizontal_swing_ = GREE_HDIR_MANUAL;
  }
}

void GreeClimate::sync_swing_mode_() {
  const bool vertical_auto = is_vertical_swing_mode(this->vertical_swing_);
  const bool horizontal_auto = is_horizontal_swing_mode(this->horizontal_swing_);
  if (vertical_auto && horizontal_auto) {
    this->swing_mode = climate::CLIMATE_SWING_BOTH;
  } else if (vertical_auto) {
    this->swing_mode = climate::CLIMATE_SWING_VERTICAL;
  } else if (horizontal_auto) {
    this->swing_mode = climate::CLIMATE_SWING_HORIZONTAL;
  } else {
    this->swing_mode = climate::CLIMATE_SWING_OFF;
  }
}

void GreeClimate::publish_swing_selects_() {
  publish_swing_select(this->vertical_swing_select_, VERTICAL_SWING_VALUES, sizeof(VERTICAL_SWING_VALUES),
                       this->vertical_swing_);
  publish_swing_select(this->horizontal_swing_select_, HORIZONTAL_SWING_VALUES, sizeof(HORIZONTAL_SWING_VALUES),
                       this->horizontal_swing_);
}

void GreeClimate::save_swing_state_() {
  if (!this->is_ready())
    return;
  const uint8_t packed = static_cast<uint8_t>((this->vertical_swing_ & 0x0F) | (this->horizontal_swing_ << 4));
  this->swing_pref_.save(&packed);
}

void GreeClimate::set_swing_(uint8_t &target, const uint8_t *table, size_t count, size_t index) {
  if (index >= count)
    return;
  target = progmem_read_byte(&table[index]);
  this->sync_swing_mode_();
  this->save_swing_state_();
  this->publish_swing_selects_();
  if (this->is_ready())
    this->transmit_state();
  this->publish_state();
}

void GreeClimate::set_vertical_swing(size_t index) {
  this->set_swing_(this->vertical_swing_, VERTICAL_SWING_VALUES, sizeof(VERTICAL_SWING_VALUES), index);
}

void GreeClimate::set_horizontal_swing(size_t index) {
  this->set_swing_(this->horizontal_swing_, HORIZONTAL_SWING_VALUES, sizeof(HORIZONTAL_SWING_VALUES), index);
}
#endif  // USE_GREE_SELECT

void GreeClimate::control(const climate::ClimateCall &call) {
  // An explicit fan selection exits YB1FA Turbo. Disabling Turbo itself leaves the effective HIGH fan selected.
  const bool clear_turbo =
      this->model_ == GREE_YB1FA && call.get_fan_mode().has_value() && this->get_feature_state(GREE_FEATURE_TURBO);
  if (clear_turbo) {
    this->feature_bits_ &= ~GREE_MODE_BIT_TURBO;
#ifdef USE_GREE_FEATURE_SWITCH
    this->publish_feature_state_(GREE_FEATURE_TURBO);
#endif
  }
#ifdef USE_GREE_SELECT
  const auto swing_mode = call.get_swing_mode();
  if (swing_mode.has_value()) {
    this->apply_swing_mode_(*swing_mode);
    this->save_swing_state_();
  }
#endif
#ifdef USE_GREE_YAG1FB3
  if (this->model_ == GREE_YAG1FB3) {
    // ECO works only in COOL. Chosen in another mode, it is kept and applied on the next switch to COOL.
    if (const auto preset = call.get_preset(); preset.has_value())
      this->eco_remembered_ = *preset == climate::CLIMATE_PRESET_ECO;
    const bool eco = this->eco_remembered_ && call.get_mode().value_or(this->mode) == climate::CLIMATE_MODE_COOL;
    // ClimateIR::control() applies the preset in the call, so it gets a copy carrying the preset in effect
    climate::ClimateCall adjusted(call);
    adjusted.set_preset(eco ? climate::CLIMATE_PRESET_ECO : climate::CLIMATE_PRESET_NONE);
    climate_ir::ClimateIR::control(adjusted);
  } else
#endif
  {
    climate_ir::ClimateIR::control(call);
  }
#ifdef USE_GREE_SELECT
  if (swing_mode.has_value())
    this->publish_swing_selects_();
#endif
}

void GreeClimate::transmit_state() {
  GreeClimateData climate_data{
      .mode = this->mode,
      .target_temperature = static_cast<uint8_t>(
          roundf(clamp<float>(this->target_temperature, this->minimum_temperature_, this->maximum_temperature_))),
      .fan_mode = this->fan_mode.value_or(climate::CLIMATE_FAN_AUTO),
      .swing_mode = this->swing_mode,
      .preset = this->preset.value_or(climate::CLIMATE_PRESET_NONE),
      .feature_bits = this->feature_bits_,
#ifdef USE_GREE_SELECT
      .vertical_swing = this->vertical_swing_,
      .horizontal_swing = this->horizontal_swing_,
#endif
  };
#ifdef USE_GREE_FAHRENHEIT
  if (this->use_fahrenheit_ && climate_data.target_temperature >= GREE_TEMP_MIN) {
    const uint8_t half_steps = fahrenheit_half_steps(this->target_temperature);
    climate_data.target_temperature = GREE_TEMP_MIN + (half_steps >> 1);
    climate_data.fahrenheit = true;
    climate_data.half_degree = half_steps & 1;
  }
#endif
#ifdef USE_GREE_IFEEL
  // The remote clears the iFeel flag in the command that turns the unit off
  climate_data.ifeel = this->ifeel_interval_s_ != 0 && this->mode != climate::CLIMATE_MODE_OFF;
#endif
#ifdef USE_GREE_YAG1FB3
  // DRY runs at fan step 1. Only the frames carry it; the published fan speed is left unchanged.
  if (this->model_ == GREE_YAG1FB3 && this->mode == climate::CLIMATE_MODE_DRY)
    climate_data.fan_mode = climate::CLIMATE_FAN_QUIET;
#endif
  const GreeState state = GreeClimateCodec::encode(this->model_, climate_data);
  GreeState second{};
  uint8_t ifeel_temperature = 0;
  uint8_t low_temp_byte = 0;
#ifdef USE_GREE_YAA1FB8_FAMILY
  if (is_yaa1fb8_family(this->model_))
    second = GreeClimateCodec::encode_yaa1fb8_second(state, climate_data.fan_mode);
#endif
#ifdef USE_GREE_YAG1FB3
  if (this->model_ == GREE_YAG1FB3)
    low_temp_byte = GreeClimateCodec::encode_yag1fb3_low_temp(climate_data.target_temperature);
#endif
#ifdef USE_GREE_IFEEL
  // Before transmit(), which clears the transmitter's buffer: the log line could run an automation that sends IR
  if (climate_data.ifeel)
    ifeel_temperature = GreeClimateCodec::ifeel_report_temperature(this->mode, this->current_temperature);
#endif
  auto transmit = this->transmitter_->transmit();
  GreeProtocol(this->model_).encode(transmit.get_data(), state, second, ifeel_temperature, low_temp_byte);
  transmit.perform();
}

#ifdef USE_GREE_RECEIVER
bool GreeClimate::on_receive(remote_base::RemoteReceiveData data) {
  // Filled in when a YAA1FB8/YAG1FB3 capture holds all three messages
  optional<climate::ClimateFanMode> exact_fan;
  uint8_t low_temp = 0;
  auto state = GreeProtocol(this->model_).decode(data, &exact_fan, &low_temp);
  if (!state.has_value())
    return false;

#ifdef USE_GREE_YAA1FB8_FAMILY
  // The second message follows the command 40 ms later with the exact fan speed
  if (is_yaa1fb8_family(this->model_) && is_yaa1fb8_second(*state)) {
    const auto fan_mode = GreeClimateCodec::decode_yaa1fb8_second(*state);
    if (!fan_mode.has_value()) {
      ESP_LOGV(TAG, "YAA1FB8/YAG1FB3 second message dropped: fan speed invalid");
      return false;
    }
    if (!keeps_fan_mode(this->model_, *state))
      this->fan_mode = fan_mode;
    this->publish_state();
    return true;
  }
#endif

#ifdef USE_GREE_YAG1FB3
  // The third message carries low target temperatures (8..15 C) on YAG1FB3; the codec rejects any other third message
  if (this->model_ == GREE_YAG1FB3) {
    if (const uint8_t third_temp = GreeClimateCodec::decode_fixed_followup(*state).value_or(0)) {
      this->target_temperature = third_temp;
      this->publish_state();
      return true;
    }
  }
#endif

  auto decoded = GreeClimateCodec::decode(this->model_, *state);
  if (!decoded.has_value()) {
    ESP_LOGD_HEX(TAG, state->data(), state->size(), GREE_STATE_FRAME_SIZE, "GREE frame rejected for model %u: %s",
                 static_cast<unsigned>(this->model_));
    return false;
  }

  this->mode = decoded->mode;
  const int half_steps = 2 * (decoded->target_temperature - GREE_TEMP_MIN) + decoded->half_degree;
  float target = GREE_TEMP_MIN + 0.5f * half_steps;
  // The panel shows (10 * 32 + 18 * GREE_TEMP_MIN + 9 * k) / 10 F; store that degree so it is sent back unchanged
  if (decoded->fahrenheit) {
    // The remote truncates the displayed Fahrenheit degree; retain that exact integer
    // through subsequent feature-only and fan-only transmissions.
    const int fahrenheit_degree = (10 * 32 + 18 * GREE_TEMP_MIN + 9 * half_steps) / 10;
    target = fahrenheit_to_celsius(static_cast<float>(fahrenheit_degree));
  }
#ifdef USE_GREE_YAG1FB3
  if (low_temp != 0)
    target = low_temp;
#endif
  this->target_temperature = target;
  if (!keeps_fan_mode(this->model_, *state)) {
    this->fan_mode = decoded->fan_mode;
#ifdef USE_GREE_YAA1FB8_FAMILY
    if (exact_fan.has_value())
      this->fan_mode = exact_fan;
#endif
  }
  this->swing_mode = decoded->swing_mode;
#ifdef USE_GREE_SELECT
  this->vertical_swing_ = decoded->vertical_swing;
  this->horizontal_swing_ = decoded->horizontal_swing;
  this->save_swing_state_();
#endif
  this->preset = decoded->preset;
#ifdef USE_GREE_YAG1FB3
  if (this->model_ == GREE_YAG1FB3 && decoded->mode == climate::CLIMATE_MODE_COOL)
    this->eco_remembered_ = (decoded->preset == climate::CLIMATE_PRESET_ECO);
#endif
  this->feature_bits_ = decoded->feature_bits;
#ifdef USE_GREE_SELECT
  this->publish_swing_selects_();
#endif
#ifdef USE_GREE_FEATURE_SWITCH
  this->publish_feature_states_();
#endif
  this->publish_state();
  return true;
}
#endif  // USE_GREE_RECEIVER

}  // namespace esphome::gree
