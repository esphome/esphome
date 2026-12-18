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

#ifdef USE_GREE_YAP1F
static constexpr remote_base::BitTimings GREE_YAP_BIT_TIMINGS{
    .bit_mark = GREE_YAP_BIT_MARK, .one_space = GREE_YAP_ONE_SPACE, .zero_space = GREE_YAP_ZERO_SPACE};
// YAP1F sends a fixed 0x70 byte in the second frame and 00 00 A0 | 00 00 A0 00 in the third.
static constexpr uint8_t GREE_YAP_SECOND_FRAME_BYTE = 0x70;
static constexpr uint8_t GREE_YAP_THIRD_FRAME_BYTE = 0xA0;
// WiFi-enabled marker (0x82 + bit 6) HeatpumpIR sends in byte 4
static constexpr uint8_t GREE_YAP_BYTE4 = 0xC2;
// The remote assumes this temperature in automatic mode
static constexpr uint8_t GREE_YAP_AUTO_TEMP = 25;
#endif

// Timings write_frame() and write_ifeel_report() produce
static constexpr uint16_t GREE_FRAME_TIMINGS = 139;
static constexpr uint16_t GREE_REPORT_TIMINGS = 35;

static constexpr uint8_t GREE_SWING_AUTO_MASK = 0x40;
#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8)
// The fixed message YAW1F sends second and YAA1FB8 third: 00 00 00 A0 | 00 00 00 A0.
static constexpr uint8_t GREE_FIXED_FOLLOWUP_BYTE = 0xA0;
#endif

#ifdef USE_GREE_YAA1FB8
// Bits the YAA1FB8 remote always sets in byte 5 of the command
static constexpr uint8_t GREE_YAA1FB8_BYTE5 = 0xC0;
// High nibble of byte 3 in the YAA1FB8 second message; the command has 0x50 there
static constexpr uint8_t GREE_YAA1FB8_SECOND_MARKER = 0x70;

// YAA1FB8 fan speeds by number: auto, then 1 (slowest) to 5. The command caps the speed at 3; the second message
// holds the full speed.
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
#endif  // USE_GREE_YAA1FB8

// The mode, fan and feature mappings use if-else: a switch becomes a lookup table in RAM on ESP8266.
static constexpr uint8_t supported_feature_mask(Model model) {
  if (model == GREE_YB1FA)
    return GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN;
  if (model == GREE_YX1FF)
    return GREE_MODE_BIT_LIGHT;
  if (model == GREE_GENERIC || model == GREE_YAG || model == GREE_YAW1F || model == GREE_YAP1F)
    return 0;
  return GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_HEALTH | GREE_MODE_BIT_XFAN;
}

static constexpr uint8_t default_feature_bits(Model model) {
  return supported_feature_mask(model) & GREE_MODE_BIT_LIGHT;
}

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
#ifdef USE_GREE_YAP1F
  if (model == GREE_YAP1F)
    return {GREE_YAP_HEADER_SPACE, GREE_YAP_MESSAGE_SPACE};
#endif
  if (model == GREE_YAC1FB9 || model == GREE_YAW1F || model == GREE_YAA1FB8)
    return {GREE_YAC1FB9_HEADER_SPACE, GREE_YAC1FB9_MESSAGE_SPACE};
  return {GREE_HEADER_SPACE, GREE_MESSAGE_SPACE};
}

template<remote_base::BitTimings TIMINGS>
static void write_frame(remote_base::RemoteTransmitData *data, const GreeState &frame, const GreeFrameSpaces &spaces) {
  data->item(GREE_HEADER_MARK, spaces.header);
  data->item_bytes<TIMINGS>(frame.data(), 4);
  // Fixed 010 between the two halves, then the message gap
  data->item(TIMINGS.bit_mark, TIMINGS.zero_space);
  data->item(TIMINGS.bit_mark, TIMINGS.one_space);
  data->item(TIMINGS.bit_mark, TIMINGS.zero_space);
  data->item(TIMINGS.bit_mark, spaces.message);
  data->item_bytes<TIMINGS>(frame.data() + 4, 4);
  data->mark(TIMINGS.bit_mark);
}

#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8)
static void write_fixed_followup(remote_base::RemoteTransmitData *data, const GreeFrameSpaces &spaces) {
  GreeState followup{};
  followup[3] = followup[7] = GREE_FIXED_FOLLOWUP_BYTE;
  data->space(GREE_FOLLOWUP_SPACE);
  write_frame<GREE_BIT_TIMINGS>(data, followup, spaces);
}
#endif

#ifdef USE_GREE_YAA1FB8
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

static bool read_frame(remote_base::RemoteReceiveData &data, GreeState &frame, const GreeFrameSpaces &spaces) {
  return data.expect_item(GREE_HEADER_MARK, spaces.header) && data.expect_bytes<GREE_BIT_TIMINGS>(frame.data(), 4) &&
         data.expect_item(GREE_BIT_MARK, GREE_ZERO_SPACE) && data.expect_item(GREE_BIT_MARK, GREE_ONE_SPACE) &&
         data.expect_item(GREE_BIT_MARK, GREE_ZERO_SPACE) && data.expect_item(GREE_BIT_MARK, spaces.message) &&
         data.expect_bytes<GREE_BIT_TIMINGS>(frame.data() + 4, 4) && data.expect_mark(GREE_BIT_MARK);
}

#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8)
static bool is_fixed_followup(const GreeState &state) {
  return state[3] == GREE_FIXED_FOLLOWUP_BYTE && state[7] == GREE_FIXED_FOLLOWUP_BYTE &&
         (state[0] | state[1] | state[2] | state[4] | state[5] | state[6]) == 0;
}
#endif

// YAC sends a 0x70 follow-up frame and YAW1F and YAA1FB8 a fixed message; none of them carries climate state.
// GreeClimate reads the YAA1FB8 0x70 message for its fan speed before it gets here.
static bool is_auxiliary_frame(Model model, const GreeState &state) {
#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8)
  if ((model == GREE_YAW1F || model == GREE_YAA1FB8) && is_fixed_followup(state))
    return true;
#endif
#ifdef USE_GREE_YAA1FB8
  if (model == GREE_YAA1FB8 && is_yaa1fb8_second(state))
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
  if (automatic) {
    return position == GREE_VDIR_SWING || position == GREE_VDIR_SWING_DOWN || position == GREE_VDIR_SWING_MIDDLE ||
           position == GREE_VDIR_SWING_UP;
  }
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
#ifdef USE_GREE_YAA1FB8
  // Speeds 3 to 5 all read as 3 here; the second message that follows gives the exact speed.
  if (model == GREE_YAA1FB8)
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
                          uint8_t ifeel_temperature) const {
  const GreeFrameSpaces spaces = frame_spaces(this->model_);
  // Each message is followed by a gap, the last one by the closing space
  uint8_t messages = 1;
  if (this->model_ == GREE_YAW1F) {
    messages = 2;
  } else if (this->model_ == GREE_YAA1FB8 || this->model_ == GREE_YAP1F) {
    messages = 3;
  }
  data->reserve(messages * (GREE_FRAME_TIMINGS + 1) + (ifeel_temperature != 0 ? GREE_REPORT_TIMINGS + 1 : 0));
  data->set_carrier_frequency(GREE_IR_FREQUENCY);

#ifdef USE_GREE_YAP1F
  if (this->model_ == GREE_YAP1F) {
    // HeatpumpIR builds YAP1F as one 25 byte buffer: each frame's checksum is also the first byte of the next
    // one. So the second frame is the command with its first byte replaced by the first frame's checksum and
    // the fixed 0x70 byte, and the third frame is fixed apart from the second frame's checksum.
    GreeState second_frame{state[GREE_STATE_FRAME_SIZE - 1], state[1], state[2], GREE_YAP_SECOND_FRAME_BYTE};
    second_frame[GREE_STATE_FRAME_SIZE - 1] = GreeProtocol::calculate_checksum(second_frame);
    GreeState third_frame{
        second_frame[GREE_STATE_FRAME_SIZE - 1], 0, 0, GREE_YAP_THIRD_FRAME_BYTE, 0, 0, GREE_YAP_THIRD_FRAME_BYTE};
    write_frame<GREE_YAP_BIT_TIMINGS>(data, state, spaces);
    data->space(spaces.message);
    write_frame<GREE_YAP_BIT_TIMINGS>(data, second_frame, spaces);
    data->space(spaces.message);
    write_frame<GREE_YAP_BIT_TIMINGS>(data, third_frame, spaces);
    data->space(0);
    return;
  }
#endif

  write_frame<GREE_BIT_TIMINGS>(data, state, spaces);
#ifdef USE_GREE_YAA1FB8
  if (this->model_ == GREE_YAA1FB8) {
    data->space(GREE_FOLLOWUP_SPACE);
    write_frame<GREE_BIT_TIMINGS>(data, second, spaces);
  }
#endif
#if defined(USE_GREE_YAW1F) || defined(USE_GREE_YAA1FB8)
  // YAW1F sends a fixed message after every command, YAA1FB8 after its second message
  if (this->model_ == GREE_YAW1F || this->model_ == GREE_YAA1FB8)
    write_fixed_followup(data, spaces);
#endif
#ifdef USE_GREE_YAA1FB8
  if (ifeel_temperature != 0) {
    data->space(GREE_YAA1FB8_REPORT_SPACE);
    write_ifeel_report(data, ifeel_temperature);
  }
#endif
  data->space(0);
}

#ifdef USE_GREE_YAA1FB8
void GreeProtocol::encode_ifeel_report(remote_base::RemoteTransmitData *data, uint8_t temperature) {
  data->reserve(GREE_REPORT_TIMINGS + 1);
  data->set_carrier_frequency(GREE_IR_FREQUENCY);
  write_ifeel_report(data, temperature);
  data->space(0);
}
#endif  // USE_GREE_YAA1FB8

#ifdef USE_GREE_RECEIVER
optional<GreeState> GreeProtocol::decode(remote_base::RemoteReceiveData data,
                                         optional<climate::ClimateFanMode> *exact_fan) const {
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

#ifdef USE_GREE_YAA1FB8
  // With a receiver idle longer than the 40 ms gaps, the second and third messages arrive in the same capture
  if (this->model_ == GREE_YAA1FB8 && data.is_valid(1)) {
    GreeState second{};
    GreeState third{};
    const bool second_read = data.expect_space(GREE_FOLLOWUP_SPACE) && read_frame(data, second, spaces) &&
                             GreeProtocol::valid_checksum(second) &&
                             std::equal(state.begin(), state.begin() + 3, second.begin());
    const auto fan_mode = second_read ? GreeClimateCodec::decode_yaa1fb8_second(second) : nullopt;
    if (!fan_mode.has_value() || !data.expect_space(GREE_FOLLOWUP_SPACE) || !read_frame(data, third, spaces) ||
        !is_fixed_followup(third)) {
      ESP_LOGV(TAG, "YAA1FB8 frame dropped: second or third message invalid");
      return {};
    }
    if (exact_fan != nullptr)
      *exact_fan = fan_mode;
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
#ifdef USE_GREE_YAP1F
  if (model == GREE_YAP1F) {
    // Mirrors HeatpumpIR's GreeYAP parameter conversion, including its quirks: automatic mode sends 25 C,
    // dry forces fan 1, and power off sends heat mode with automatic fan.
    GreeState yap_state{};
    uint8_t temperature = clamp<uint8_t>(data.target_temperature, GREE_TEMP_MIN, GREE_TEMP_MAX);
    if (data.mode == climate::CLIMATE_MODE_OFF) {
      yap_state[0] = GREE_MODE_HEAT;
    } else {
      yap_state[0] =
          GreeClimateCodec::encode_fan_mode(model, data.fan_mode) | GreeClimateCodec::encode_operation_mode(data.mode);
      if (data.mode == climate::CLIMATE_MODE_HEAT_COOL) {
        temperature = GREE_YAP_AUTO_TEMP;
      } else if (data.mode == climate::CLIMATE_MODE_DRY) {
        yap_state[0] = GreeClimateCodec::encode_operation_mode(data.mode) | GREE_FAN_1;
      }
    }
    yap_state[1] = temperature - GREE_TEMP_MIN;
    yap_state[2] = GREE_MODE_BIT_LIGHT;
    yap_state[3] = 0x50;
    yap_state[4] = GREE_YAP_BYTE4;
    yap_state[GREE_STATE_FRAME_SIZE - 1] = GreeProtocol::calculate_checksum(yap_state);
    return yap_state;
  }
#endif
  GreeState state{0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00};
  const uint8_t vertical_swing = GreeClimateCodec::encode_vertical_swing(data.swing_mode);
  const uint8_t horizontal_swing = GreeClimateCodec::encode_horizontal_swing(data.swing_mode);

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
    if (vertical_swing == GREE_VDIR_SWING || horizontal_swing == GREE_HDIR_SWING)
      state[0] |= GREE_SWING_AUTO_MASK;
  }

  // YAC, like YAG, keeps vertical swing in the low nibble of byte 4; the byte 0 swing flag alone is not enough.
  if (model == GREE_YAC || model == GREE_YAG || model == GREE_YAW1F)
    state[4] = vertical_swing | (horizontal_swing << 4);

  if (model == GREE_YAA || model == GREE_YAC || model == GREE_YAC1FB9) {
    state[6] = 0x20;
    if (vertical_swing == GREE_VDIR_SWING)
      state[0] |= GREE_SWING_AUTO_MASK;
  }

#ifdef USE_GREE_YAA1FB8
  if (model == GREE_YAA1FB8) {
    state[5] = GREE_YAA1FB8_BYTE5 | (data.ifeel ? GREE_IFEEL_BIT : 0);
    if (vertical_swing == GREE_VDIR_SWING)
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
  return state;
}

#ifdef USE_GREE_YAA1FB8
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

#ifdef USE_GREE_RECEIVER
optional<GreeClimateData> GreeClimateCodec::decode(Model model, const GreeState &state) {
  if (model == GREE_YB1FA || model == GREE_YX1FF)
    return GreeClimateCodec::decode_model_a(model, state);
  return GreeClimateCodec::decode_legacy(model, state);
}

#ifdef USE_GREE_YAA1FB8
optional<climate::ClimateFanMode> GreeClimateCodec::decode_yaa1fb8_second(const GreeState &state) {
  const uint8_t speed = state[6] >> 4;
  // The fan speed must agree with the capped speed in byte 0, which repeats the command's
  if (!is_yaa1fb8_second(state) || speed >= YAA1FB8_FAN_SPEED_COUNT || (state[0] & 0x30) != yaa1fb8_command_fan(speed))
    return {};
  return yaa1fb8_fan_mode(speed);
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
#ifdef USE_GREE_YAA1FB8
  if (model == GREE_YAA1FB8)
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

uint8_t GreeClimateCodec::encode_horizontal_swing(climate::ClimateSwingMode swing_mode) {
  switch (swing_mode) {
    case climate::CLIMATE_SWING_HORIZONTAL:
    case climate::CLIMATE_SWING_BOTH:
      return GREE_HDIR_SWING;
    default:
      return GREE_HDIR_MANUAL;
  }
}

uint8_t GreeClimateCodec::encode_vertical_swing(climate::ClimateSwingMode swing_mode) {
  switch (swing_mode) {
    case climate::CLIMATE_SWING_VERTICAL:
    case climate::CLIMATE_SWING_BOTH:
      return GREE_VDIR_SWING;
    default:
      return GREE_VDIR_MANUAL;
  }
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

  const uint8_t vertical = state[4] & 0x0F;
  const uint8_t horizontal = (state[4] >> 4) & 0x07;
  bool swing_vertical = false;
  bool swing_horizontal = false;

  switch (model) {
    case GREE_YAG:
    case GREE_YAW1F:
    case GREE_YAC:
      // On YAC1FB bit 6 does not reliably identify vertical swing; use vane fields for both axes.
      swing_vertical = is_valid_vertical_swing(true, vertical);
      swing_horizontal = horizontal == GREE_HDIR_SWING;
      break;
    case GREE_GENERIC:
    case GREE_YAN:
    case GREE_YAA:
    case GREE_YAC1FB9:
    default:
      // ESPHome's YAN transmitter stores automatic vertical swing in byte 4, while YAA/YAC1FB9 use bit 6.
      // Accept either representation so branded remotes using the standard GREE layout are handled as well.
      swing_vertical = (state[0] & GREE_SWING_AUTO_MASK) || is_valid_vertical_swing(true, vertical);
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
  if (model == GREE_YX1FF || model == GREE_YAA1FB8)
    this->fan_modes_.insert(climate::CLIMATE_FAN_QUIET);
  if (model == GREE_YAA1FB8)
    this->fan_modes_.insert(climate::CLIMATE_FAN_MIDDLE);
  if (has_sleep_preset(model)) {
    this->presets_.insert(climate::CLIMATE_PRESET_NONE);
    this->presets_.insert(climate::CLIMATE_PRESET_SLEEP);
  }

#ifdef USE_GREE_YAP1F
  // YAP1F has no swing IR control in the current frame layout.
  if (model == GREE_YAP1F)
    this->swing_modes_ = {climate::CLIMATE_SWING_OFF};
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

#if defined(USE_GREE_FEATURE_SWITCH) || defined(USE_GREE_IFEEL)
void GreeClimate::setup() {
  climate_ir::ClimateIR::setup();
#ifdef USE_GREE_IFEEL
  if (this->ifeel_interval_s_ != 0)
    this->set_interval(this->ifeel_interval_s_ * 1000U, [this]() { this->transmit_ifeel_report_(); });
#endif
#ifdef USE_GREE_FEATURE_SWITCH
  // Apply every restored switch, then send one frame. Models that receive feature state have restoring disabled,
  // so their switches show the current feature bits instead.
  bool restored = false;
  for (size_t feature = 0; feature < this->feature_switches_.size(); feature++) {
    auto *feature_switch = this->feature_switches_[feature];
    if (feature_switch == nullptr)
      continue;
    if (auto initial = feature_switch->get_initial_state_with_restore_mode()) {
      // What control() would hand the switch's apply body
      assign_bits(this->feature_bits_, gree_feature_bit(static_cast<GreeFeature>(feature)),
                  *initial != feature_switch->is_inverted());
      restored = true;
    }
    this->publish_feature_state_(static_cast<GreeFeature>(feature));
  }
  if (restored)
    this->transmit_state();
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

#ifdef USE_GREE_RECEIVER
void GreeClimate::publish_feature_states_() {
  for (size_t feature = 0; feature < this->feature_switches_.size(); feature++)
    this->publish_feature_state_(static_cast<GreeFeature>(feature));
}
#endif
#endif  // USE_GREE_FEATURE_SWITCH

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
  climate_ir::ClimateIR::control(call);
}

void GreeClimate::transmit_state() {
  GreeClimateData climate_data{
      .mode = this->mode,
      .target_temperature =
          static_cast<uint8_t>(roundf(clamp<float>(this->target_temperature, GREE_TEMP_MIN, GREE_TEMP_MAX))),
      .fan_mode = this->fan_mode.value_or(climate::CLIMATE_FAN_AUTO),
      .swing_mode = this->swing_mode,
      .preset = this->preset.value_or(climate::CLIMATE_PRESET_NONE),
      .feature_bits = this->feature_bits_,
  };
#ifdef USE_GREE_FAHRENHEIT
  if (this->use_fahrenheit_) {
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
  const GreeState state = GreeClimateCodec::encode(this->model_, climate_data);
  GreeState second{};
  uint8_t ifeel_temperature = 0;
#ifdef USE_GREE_YAA1FB8
  if (this->model_ == GREE_YAA1FB8)
    second = GreeClimateCodec::encode_yaa1fb8_second(state, climate_data.fan_mode);
#endif
#ifdef USE_GREE_IFEEL
  // Before transmit(), which clears the transmitter's buffer: the log line could run an automation that sends IR
  if (climate_data.ifeel)
    ifeel_temperature = GreeClimateCodec::ifeel_report_temperature(this->mode, this->current_temperature);
#endif
  auto transmit = this->transmitter_->transmit();
  GreeProtocol(this->model_).encode(transmit.get_data(), state, second, ifeel_temperature);
  transmit.perform();
}

#ifdef USE_GREE_RECEIVER
bool GreeClimate::on_receive(remote_base::RemoteReceiveData data) {
  // Filled in when a YAA1FB8 capture holds all three messages
  optional<climate::ClimateFanMode> exact_fan;
  auto state = GreeProtocol(this->model_).decode(data, &exact_fan);
  if (!state.has_value())
    return false;

#ifdef USE_GREE_YAA1FB8
  // The second message follows the command 40 ms later with the exact fan speed
  if (this->model_ == GREE_YAA1FB8 && is_yaa1fb8_second(*state)) {
    const auto fan_mode = GreeClimateCodec::decode_yaa1fb8_second(*state);
    if (!fan_mode.has_value()) {
      ESP_LOGV(TAG, "YAA1FB8 second message dropped: fan speed invalid");
      return false;
    }
    this->fan_mode = fan_mode;
    this->publish_state();
    return true;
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
  this->target_temperature = target;
  this->fan_mode = decoded->fan_mode;
#ifdef USE_GREE_YAA1FB8
  if (exact_fan.has_value())
    this->fan_mode = exact_fan;
#endif
  this->swing_mode = decoded->swing_mode;
  this->preset = decoded->preset;
  this->feature_bits_ = decoded->feature_bits;
#ifdef USE_GREE_FEATURE_SWITCH
  this->publish_feature_states_();
#endif
  this->publish_state();
  return true;
}
#endif  // USE_GREE_RECEIVER

}  // namespace esphome::gree
