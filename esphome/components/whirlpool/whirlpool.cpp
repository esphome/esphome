#include "whirlpool.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>

namespace esphome::whirlpool {

ESPHOME_LOG_TAG(TAG, "whirlpool.climate");

const uint16_t WHIRLPOOL_HEADER_MARK = 9000;
const uint16_t WHIRLPOOL_HEADER_SPACE = 4494;
const uint16_t WHIRLPOOL_BIT_MARK = 572;
static constexpr remote_base::BitTimings WHIRLPOOL_BIT_TIMINGS{
    .bit_mark = WHIRLPOOL_BIT_MARK, .one_space = 1659, .zero_space = 553};
const uint32_t WHIRLPOOL_GAP = 7960;

const uint32_t WHIRLPOOL_CARRIER_FREQUENCY = 38000;

const uint8_t WHIRLPOOL_STATE_LENGTH = 21;
static constexpr uint8_t WHIRLPOOL_FIRST_DIVIDER = 6;
static constexpr uint8_t WHIRLPOOL_SECOND_DIVIDER = 14;

const uint8_t WHIRLPOOL_HEAT = 0;
const uint8_t WHIRLPOOL_DRY = 3;
const uint8_t WHIRLPOOL_COOL = 2;
const uint8_t WHIRLPOOL_FAN = 4;
const uint8_t WHIRLPOOL_AUTO = 1;

const uint8_t WHIRLPOOL_FAN_AUTO = 0;
const uint8_t WHIRLPOOL_FAN_HIGH = 1;
const uint8_t WHIRLPOOL_FAN_MED = 2;
const uint8_t WHIRLPOOL_FAN_LOW = 3;

const uint8_t WHIRLPOOL_FAN_MASK = 0x03;

const uint8_t WHIRLPOOL_SWING_MASK = 128;    // byte 2
const uint8_t WHIRLPOOL_SWING_BYTE8 = 0x40;  // byte 8

const uint8_t WHIRLPOOL_POWER = 0x04;

// Hisense ARG model; unused constexpr values cost nothing in DG11J1-only builds
static constexpr uint8_t HISENSE_ARG_DISPLAY_ON = 0x80;     // byte 11
static constexpr uint8_t HISENSE_ARG_AMBIENT_TEMP = 0x18;   // byte 12, 24 C
static constexpr uint8_t HISENSE_ARG_POWER_TOGGLE = 0x01;   // byte 15
static constexpr uint8_t HISENSE_ARG_SETTINGS_ONLY = 0x02;  // byte 15
static constexpr uint8_t HISENSE_ARG_FIXED_TEMP_STEP = 7;   // auto and fan-only send 23 C

// Hitachi HCRA31NEWH model: power is a state in every frame
static constexpr uint8_t HITACHI_BYTE10 = 0x20;      // byte 10
static constexpr uint8_t HITACHI_COOL = 0x02;        // byte 15
static constexpr uint8_t HITACHI_OFF = 0x01;         // byte 15
static constexpr uint8_t HITACHI_BYTE18_ON = 0x38;   // byte 18
static constexpr uint8_t HITACHI_BYTE18_OFF = 0x28;  // byte 18
static constexpr uint8_t HITACHI_BYTE19 = 0x08;      // byte 19

// Whirlpool 112-bit "WLP" protocol (e.g. SAI12B33SED0)
static constexpr uint8_t WLP_STATE_LENGTH = 14;
static constexpr uint16_t WLP_HEADER_MARK = 3350;
static constexpr uint16_t WLP_HEADER_SPACE = 1375;
static constexpr uint16_t WLP_BIT_MARK = 560;
static constexpr remote_base::BitTimings WLP_BIT_TIMINGS{
    .bit_mark = WLP_BIT_MARK, .one_space = 1045, .zero_space = 310};
static constexpr uint32_t WLP_FRAME_TIMINGS = 2 + WLP_STATE_LENGTH * 16 + 2;

static constexpr uint8_t WLP_HDR_0 = 0x57;  // 'W'
static constexpr uint8_t WLP_HDR_1 = 0x4C;  // 'L'
static constexpr uint8_t WLP_HDR_2 = 0x50;  // 'P'

static constexpr uint8_t WLP_ECO_MASK = 0x40;       // byte 4
static constexpr uint8_t WLP_SILENT_MASK = 0x80;    // byte 4
static constexpr uint8_t WLP_POWER_BASE = 0x20;     // byte 5
static constexpr uint8_t WLP_POWER_MASK = 0x04;     // byte 5
static constexpr uint8_t WLP_TURBO_B5_MASK = 0x40;  // byte 5
static constexpr uint8_t WLP_DISPLAY_MASK = 0x20;   // byte 6
static constexpr uint8_t WLP_TEMP_OFFSET = 31;      // byte 7: 31 - temp
static constexpr uint8_t WLP_VSWING_MASK = 0x38;    // byte 8
static constexpr uint8_t WLP_TURBO_B8_MASK = 0x40;  // byte 8
static constexpr uint8_t WLP_SLEEP_MASK = 0x80;     // byte 8

static constexpr uint8_t WLP_MODE_HEAT = 0x01;
static constexpr uint8_t WLP_MODE_DRY = 0x02;
static constexpr uint8_t WLP_MODE_COOL = 0x03;
static constexpr uint8_t WLP_MODE_FAN = 0x07;
static constexpr uint8_t WLP_MODE_AUTO = 0x08;

static constexpr uint8_t WLP_FAN_AUTO = 0x00;
static constexpr uint8_t WLP_FAN_LOW = 0x02;
static constexpr uint8_t WLP_FAN_MED = 0x03;
static constexpr uint8_t WLP_FAN_HIGH = 0x05;
static constexpr uint8_t WLP_FAN_MASK = 0x07;  // byte 8

// Header, 21 bytes of 8 bits, two dividers and the footer mark
static constexpr uint32_t WHIRLPOOL_FRAME_TIMINGS = 2 + WHIRLPOOL_STATE_LENGTH * 16 + 2 * 2 + 1;

using climate_ir::find_ir_code;
using climate_ir::from_ir_code;
using climate_ir::IRCode;
using climate_ir::to_ir_code;

// Off is not listed: it is sent as a power toggle or state
static constexpr IRCode MODES[] PROGMEM = {
    {climate::CLIMATE_MODE_HEAT_COOL, WHIRLPOOL_AUTO}, {climate::CLIMATE_MODE_HEAT, WHIRLPOOL_HEAT},
    {climate::CLIMATE_MODE_COOL, WHIRLPOOL_COOL},      {climate::CLIMATE_MODE_DRY, WHIRLPOOL_DRY},
    {climate::CLIMATE_MODE_FAN_ONLY, WHIRLPOOL_FAN},
};
static constexpr IRCode FANS[] PROGMEM = {
    {climate::CLIMATE_FAN_AUTO, WHIRLPOOL_FAN_AUTO},
    {climate::CLIMATE_FAN_HIGH, WHIRLPOOL_FAN_HIGH},
    {climate::CLIMATE_FAN_MEDIUM, WHIRLPOOL_FAN_MED},
    {climate::CLIMATE_FAN_LOW, WHIRLPOOL_FAN_LOW},
};

static constexpr IRCode WLP_MODES[] PROGMEM = {
    {climate::CLIMATE_MODE_HEAT_COOL, WLP_MODE_AUTO}, {climate::CLIMATE_MODE_HEAT, WLP_MODE_HEAT},
    {climate::CLIMATE_MODE_COOL, WLP_MODE_COOL},      {climate::CLIMATE_MODE_DRY, WLP_MODE_DRY},
    {climate::CLIMATE_MODE_FAN_ONLY, WLP_MODE_FAN},
};
static constexpr IRCode WLP_FANS[] PROGMEM = {
    {climate::CLIMATE_FAN_AUTO, WLP_FAN_AUTO},
    {climate::CLIMATE_FAN_HIGH, WLP_FAN_HIGH},
    {climate::CLIMATE_FAN_MEDIUM, WLP_FAN_MED},
    {climate::CLIMATE_FAN_LOW, WLP_FAN_LOW},
};

WhirlpoolClimate::WhirlpoolClimate()
    : climate_ir::ClimateIR(
          WHIRLPOOL_DG11J1_3A_TEMP_MIN, WHIRLPOOL_DG11J1_3A_TEMP_MAX, 1.0f, true, true,
          {climate::CLIMATE_FAN_AUTO, climate::CLIMATE_FAN_LOW, climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_FAN_HIGH},
          {climate::CLIMATE_SWING_OFF, climate::CLIMATE_SWING_VERTICAL}),
      model_(MODEL_DG11J1_3A) {}

void WhirlpoolClimate::transmit_state() {
  this->last_transmit_time_ = millis();  // setting the time of the last transmission.
  if (this->is_wlp_()) {
    this->transmit_wlp_();
    return;
  }
  uint8_t remote_state[WHIRLPOOL_STATE_LENGTH];
  memset(remote_state, 0, sizeof(remote_state));
  put_be16(remote_state, this->remote_id_());
  remote_state[6] = 0x80;
  remote_state[18] = 0x08;

  const bool powered_on = this->mode != climate::CLIMATE_MODE_OFF;
  // Hitachi sends power as a state instead of a toggle
  const bool power_toggle = !this->is_hitachi_hcra31newh_() && powered_on != this->powered_on_assumed;
  if (power_toggle) {
    // Set power toggle command
    remote_state[2] = 4;
    remote_state[15] = 1;
  }
  this->powered_on_assumed = powered_on;
  if (const auto entry = find_ir_code(MODES, this->mode, false)) {
    remote_state[3] = entry->code;
    // Auto also sets fan auto, auto temperature and sleep off
    remote_state[15] = this->mode == climate::CLIMATE_MODE_HEAT_COOL ? 0x17 : 6;
  } else if (this->mode == climate::CLIMATE_MODE_OFF && (this->is_hisense_arg_() || this->is_hitachi_hcra31newh_())) {
    // These remotes keep the cool code in the power-off frame
    remote_state[3] = WHIRLPOOL_COOL;
  }

  const bool hisense_arg = this->is_hisense_arg_();

  // Temperature
  auto temp = (uint8_t) roundf(clamp(this->target_temperature, this->temperature_min_(), this->temperature_max_()));
  const auto temp_step = (uint8_t) (temp - this->temperature_min_());
  this->target_temperature = temp;  // publish what the unit was sent
  if (hisense_arg && this->fixed_temp_mode_()) {
    remote_state[3] |= HISENSE_ARG_FIXED_TEMP_STEP << 4;
  } else {
    remote_state[3] |= temp_step << 4;
  }

  // Fan speed
  remote_state[2] |= to_ir_code(FANS, this->fan_mode.value_or(climate::CLIMATE_FAN_AUTO), WHIRLPOOL_FAN_AUTO);

  // Swing
  ESP_LOGV(TAG, "send swing %s", this->send_swing_cmd_ ? LOG_STR_LITERAL("true") : LOG_STR_LITERAL("false"));
  if (hisense_arg) {
    // This model sends swing as a state on every frame; the DG11J1 remotes send a toggle
    if (this->swing_mode == climate::CLIMATE_SWING_VERTICAL) {
      remote_state[2] |= WHIRLPOOL_SWING_MASK;
      remote_state[8] = WHIRLPOOL_SWING_BYTE8;
    }
  } else if (this->send_swing_cmd_) {
    if (this->swing_mode == climate::CLIMATE_SWING_VERTICAL || this->swing_mode == climate::CLIMATE_SWING_OFF) {
      remote_state[2] |= WHIRLPOOL_SWING_MASK;
      remote_state[8] |= WHIRLPOOL_SWING_BYTE8;
    }
  }

  if (hisense_arg)
    this->encode_hisense_arg_(remote_state, power_toggle, temp_step);
  if (this->is_hitachi_hcra31newh_())
    this->encode_hitachi_hcra31newh_(remote_state);

  // Checksum
  remote_state[13] = xor_bytes(&remote_state[2], 11, remote_state[13]);
  remote_state[20] = xor_bytes(&remote_state[14], 6, remote_state[20]);

  ESP_LOGV_HEX(TAG, remote_state, WHIRLPOOL_STATE_LENGTH, WHIRLPOOL_STATE_LENGTH, "Sending: %s");

  // Send code
  auto transmit = this->transmitter_->transmit();
  auto *data = transmit.get_data();
  data->reserve(WHIRLPOOL_FRAME_TIMINGS);

  data->set_carrier_frequency(38000);

  // Header
  data->mark(WHIRLPOOL_HEADER_MARK);
  data->space(WHIRLPOOL_HEADER_SPACE);
  // Data
  for (uint8_t i = 0; i < WHIRLPOOL_STATE_LENGTH; i++) {
    if (i == WHIRLPOOL_FIRST_DIVIDER || i == WHIRLPOOL_SECOND_DIVIDER) {
      // Divider
      data->mark(WHIRLPOOL_BIT_MARK);
      data->space(WHIRLPOOL_GAP);
    }
    data->item_bytes<WHIRLPOOL_BIT_TIMINGS>(remote_state + i, 1);
  }
  // Footer
  data->mark(WHIRLPOOL_BIT_MARK);

  transmit.perform();
}

bool WhirlpoolClimate::fixed_temp_mode_() const {
  return this->mode == climate::CLIMATE_MODE_HEAT_COOL || this->mode == climate::CLIMATE_MODE_FAN_ONLY;
}

void WhirlpoolClimate::encode_hisense_arg_(uint8_t *remote_state, bool power_toggle, uint8_t temp_step) const {
#ifdef USE_WHIRLPOOL_HISENSE_ARG
  remote_state[11] = HISENSE_ARG_DISPLAY_ON;
  remote_state[12] = HISENSE_ARG_AMBIENT_TEMP;
  remote_state[15] = power_toggle ? HISENSE_ARG_POWER_TOGGLE : HISENSE_ARG_SETTINGS_ONLY;

  switch (this->mode) {
    case climate::CLIMATE_MODE_DRY:
      // The unit runs these fan speeds itself; the user's choice is kept for the next mode change
      remote_state[2] &= ~WHIRLPOOL_FAN_MASK;
      break;
    case climate::CLIMATE_MODE_FAN_ONLY:
      if ((remote_state[2] & WHIRLPOOL_FAN_MASK) == WHIRLPOOL_FAN_AUTO) {
        remote_state[2] |= WHIRLPOOL_FAN_MED;
      }
      break;
    case climate::CLIMATE_MODE_HEAT_COOL:
      // Auto sends the target as one of four range codes in byte 2 bits 6:4 instead of the temperature nibble.
      // Taken from the HPA-4911 firmware: 16 to 21 C, 22 C, 24 C, and everything else (23 C and 25 C up) share a code.
      if (temp_step < 6) {
        remote_state[2] |= 0x30;
      } else if (temp_step == 6) {
        remote_state[2] |= 0x50;
      } else if (temp_step == 8) {
        remote_state[2] |= 0x40;
      } else {
        remote_state[2] |= 0x20;
      }
      break;
    default:
      break;
  }
#endif
}

void WhirlpoolClimate::encode_hitachi_hcra31newh_(uint8_t *remote_state) const {
#ifdef USE_WHIRLPOOL_HITACHI_HCRA31NEWH
  remote_state[10] = HITACHI_BYTE10;
  remote_state[18] = HITACHI_BYTE18_ON;
  remote_state[19] = HITACHI_BYTE19;
  // The unit takes the whole state from every frame: only the off frame carries the power bit
  switch (this->mode) {
    case climate::CLIMATE_MODE_COOL:
      remote_state[15] = HITACHI_COOL;
      break;
    case climate::CLIMATE_MODE_OFF:
      remote_state[2] |= WHIRLPOOL_POWER;
      remote_state[15] = HITACHI_OFF;
      remote_state[18] = HITACHI_BYTE18_OFF;
      break;
    default:
      break;
  }
#endif
}

bool WhirlpoolClimate::on_receive(remote_base::RemoteReceiveData data) {
  // Check if the esp isn't currently transmitting.
  if (millis() - this->last_transmit_time_ < 500) {
    ESP_LOGV(TAG, "Blocked receive because of current trasmittion");
    return false;
  }
  if (this->is_wlp_()) {
    return this->receive_wlp_(data);
  }

  // Validate header
  if (!data.expect_item(WHIRLPOOL_HEADER_MARK, WHIRLPOOL_HEADER_SPACE)) {
    ESP_LOGV(TAG, "Header fail");
    return false;
  }

  uint8_t remote_state[WHIRLPOOL_STATE_LENGTH];
  memset(remote_state, 0, sizeof(remote_state));
  bool skip_footer = false;
  // Read all bytes.
  for (int i = 0; i < WHIRLPOOL_STATE_LENGTH; i++) {
    if (i == WHIRLPOOL_FIRST_DIVIDER || i == WHIRLPOOL_SECOND_DIVIDER) {
      if (!data.expect_item(WHIRLPOOL_BIT_MARK, WHIRLPOOL_GAP))
        return false;
    }
    // The Hitachi remote always sends all 21 bytes; byte 18 holds its power state
    if (i == WHIRLPOOL_SECOND_DIVIDER && !data.is_valid() && !this->is_hitachi_hcra31newh_()) {
      // Remote control only sent 14 bytes, nothing more to read, not even the footer
      ESP_LOGV(TAG, "Remote control only sent %d bytes", i);
      skip_footer = true;
      break;
    }
    if (!data.expect_bytes<WHIRLPOOL_BIT_TIMINGS>(remote_state + i, 1))
      return false;
  }
  // Validate footer
  if (!data.expect_mark(WHIRLPOOL_BIT_MARK) && !skip_footer) {
    ESP_LOGV(TAG, "Footer fail");
    return false;
  }

  // Calculate  checksum and compare with signal value.
  uint8_t checksum13 = xor_bytes(&remote_state[2], 11);
  uint8_t checksum20 = xor_bytes(&remote_state[14], 6);

  if (checksum13 != remote_state[13] || (!skip_footer && checksum20 != remote_state[20])) {
    ESP_LOGVV(TAG, "Checksum fail");
    return false;
  }

  ESP_LOGV_HEX(TAG, remote_state, WHIRLPOOL_STATE_LENGTH, WHIRLPOOL_STATE_LENGTH, "Received: %s");

  // verify header remote code
  if (encode_uint16(remote_state[0], remote_state[1]) != this->remote_id_())
    return false;

  // powr on/off button
  ESP_LOGV(TAG, "Power: %02X", (remote_state[2] & WHIRLPOOL_POWER));

  if (this->is_hitachi_hcra31newh_()) {
    // Power is a state: byte 18 says whether the unit is off
    this->powered_on_assumed = remote_state[18] != HITACHI_BYTE18_OFF;
    if (!this->powered_on_assumed)
      this->mode = climate::CLIMATE_MODE_OFF;
  } else if ((remote_state[2] & WHIRLPOOL_POWER) == WHIRLPOOL_POWER) {
    auto powered_on = this->mode != climate::CLIMATE_MODE_OFF;

    if (powered_on) {
      this->mode = climate::CLIMATE_MODE_OFF;
      this->powered_on_assumed = false;
    } else {
      this->powered_on_assumed = true;
    }
  }

  // Set received mode
  if (powered_on_assumed) {
    auto mode = remote_state[3] & 0x7;
    ESP_LOGV(TAG, "Mode: %02X", mode);
    this->mode = from_ir_code(MODES, mode, this->mode);
  }

  // Set received temp; Hisense ARG sends fixed values in auto and fan-only
  const bool hisense_arg = this->is_hisense_arg_();
  if (!hisense_arg || !this->fixed_temp_mode_()) {
    int temp = remote_state[3] & 0xF0;
    ESP_LOGVV(TAG, "Temperature Raw: %02X", temp);
    temp = (uint8_t) temp >> 4;
    temp = std::min(temp + static_cast<int>(this->temperature_min_()), static_cast<int>(this->temperature_max_()));
    ESP_LOGVV(TAG, "Temperature Climate: %u", temp);
    this->target_temperature = temp;
  }

  // Set received fan speed
  auto fan = remote_state[2] & WHIRLPOOL_FAN_MASK;
  ESP_LOGVV(TAG, "Fan: %02X", fan);
  this->fan_mode = from_ir_code(FANS, fan, climate::CLIMATE_FAN_AUTO);

  // Set received swing status
  if (hisense_arg) {
    this->swing_mode =
        (remote_state[8] & WHIRLPOOL_SWING_BYTE8) ? climate::CLIMATE_SWING_VERTICAL : climate::CLIMATE_SWING_OFF;
  } else if ((remote_state[2] & WHIRLPOOL_SWING_MASK) == WHIRLPOOL_SWING_MASK &&
             remote_state[8] == WHIRLPOOL_SWING_BYTE8) {
    ESP_LOGVV(TAG, "Swing toggle pressed ");
    if (this->swing_mode == climate::CLIMATE_SWING_OFF) {
      this->swing_mode = climate::CLIMATE_SWING_VERTICAL;
    } else {
      this->swing_mode = climate::CLIMATE_SWING_OFF;
    }
  }

  this->publish_state();
  return true;
}

void WhirlpoolClimate::transmit_wlp_() {
#ifdef USE_WHIRLPOOL_WLP
  uint8_t remote_state[WLP_STATE_LENGTH] = {0};

  remote_state[0] = WLP_HDR_0;
  remote_state[1] = WLP_HDR_1;
  remote_state[2] = WLP_HDR_2;
  remote_state[5] = WLP_POWER_BASE | WLP_POWER_MASK;
  remote_state[6] = WLP_DISPLAY_MASK;

  if (const auto entry = find_ir_code(WLP_MODES, this->mode, false)) {
    remote_state[6] |= entry->code;
  } else {
    remote_state[5] &= ~WLP_POWER_MASK;
    remote_state[6] |= WLP_MODE_COOL;
  }

  auto temp =
      static_cast<uint8_t>(roundf(clamp(this->target_temperature, this->temperature_min_(), this->temperature_max_())));
  this->target_temperature = temp;
  remote_state[7] = static_cast<uint8_t>(WLP_TEMP_OFFSET - temp);

  auto fan = this->fan_mode.value_or(climate::CLIMATE_FAN_AUTO);
  if (fan == climate::CLIMATE_FAN_QUIET) {
    remote_state[4] |= WLP_SILENT_MASK;
  } else {
    remote_state[8] |= to_ir_code(WLP_FANS, fan, WLP_FAN_AUTO);
  }

  switch (this->preset.value_or(climate::CLIMATE_PRESET_NONE)) {
    case climate::CLIMATE_PRESET_ECO:
      remote_state[4] |= WLP_ECO_MASK;
      break;
    case climate::CLIMATE_PRESET_BOOST:
      remote_state[5] |= WLP_TURBO_B5_MASK;
      remote_state[8] |= WLP_TURBO_B8_MASK;
      break;
    case climate::CLIMATE_PRESET_SLEEP:
      remote_state[8] |= WLP_SLEEP_MASK;
      break;
    default:
      break;
  }

  if (this->swing_mode == climate::CLIMATE_SWING_VERTICAL) {
    remote_state[8] |= WLP_VSWING_MASK;
  }

  remote_state[WLP_STATE_LENGTH - 1] = sum_bytes(remote_state, WLP_STATE_LENGTH - 1);

  ESP_LOGV_HEX(TAG, remote_state, WLP_STATE_LENGTH, WLP_STATE_LENGTH, "Sending WLP: %s");

  auto transmit = this->transmitter_->transmit();
  auto *data = transmit.get_data();
  data->reserve(WLP_FRAME_TIMINGS);
  data->set_carrier_frequency(WHIRLPOOL_CARRIER_FREQUENCY);
  data->mark(WLP_HEADER_MARK);
  data->space(WLP_HEADER_SPACE);
  data->item_bytes<WLP_BIT_TIMINGS>(remote_state, WLP_STATE_LENGTH);
  data->mark(WLP_BIT_MARK);
  data->space(WLP_HEADER_SPACE);  // the gap after the frame is as long as the header space
  transmit.perform();
#endif
}

bool WhirlpoolClimate::receive_wlp_(remote_base::RemoteReceiveData &data) {
#ifdef USE_WHIRLPOOL_WLP
  if (!data.expect_item(WLP_HEADER_MARK, WLP_HEADER_SPACE)) {
    ESP_LOGV(TAG, "WLP header fail");
    return false;
  }

  uint8_t remote_state[WLP_STATE_LENGTH];
  if (!data.expect_bytes<WLP_BIT_TIMINGS>(remote_state, WLP_STATE_LENGTH)) {
    ESP_LOGV(TAG, "WLP data fail");
    return false;
  }
  if (!data.expect_mark(WLP_BIT_MARK)) {
    ESP_LOGV(TAG, "WLP footer fail");
    return false;
  }

  if (remote_state[0] != WLP_HDR_0 || remote_state[1] != WLP_HDR_1 || remote_state[2] != WLP_HDR_2) {
    return false;
  }

  if (sum_bytes(remote_state, WLP_STATE_LENGTH - 1) != remote_state[WLP_STATE_LENGTH - 1]) {
    ESP_LOGVV(TAG, "WLP checksum fail");
    return false;
  }

  ESP_LOGV_HEX(TAG, remote_state, WLP_STATE_LENGTH, WLP_STATE_LENGTH, "Received WLP: %s");

  if ((remote_state[5] & WLP_POWER_MASK) == 0) {
    this->mode = climate::CLIMATE_MODE_OFF;
  } else {
    this->mode = from_ir_code(WLP_MODES, low_nibble(remote_state[6]), this->mode);
  }

  int temp = WLP_TEMP_OFFSET - low_nibble(remote_state[7]);
  this->target_temperature =
      clamp(temp, static_cast<int>(this->temperature_min_()), static_cast<int>(this->temperature_max_()));

  if ((remote_state[4] & WLP_SILENT_MASK) != 0) {
    this->fan_mode = climate::CLIMATE_FAN_QUIET;
  } else {
    this->fan_mode =
        from_ir_code(WLP_FANS, static_cast<uint8_t>(remote_state[8] & WLP_FAN_MASK), climate::CLIMATE_FAN_AUTO);
  }

  if ((remote_state[5] & WLP_TURBO_B5_MASK) || (remote_state[8] & WLP_TURBO_B8_MASK)) {
    this->preset = climate::CLIMATE_PRESET_BOOST;
  } else if (remote_state[8] & WLP_SLEEP_MASK) {
    this->preset = climate::CLIMATE_PRESET_SLEEP;
  } else if (remote_state[4] & WLP_ECO_MASK) {
    this->preset = climate::CLIMATE_PRESET_ECO;
  } else {
    this->preset = climate::CLIMATE_PRESET_NONE;
  }

  this->swing_mode = ((remote_state[8] & WLP_VSWING_MASK) == WLP_VSWING_MASK) ? climate::CLIMATE_SWING_VERTICAL
                                                                              : climate::CLIMATE_SWING_OFF;

  this->publish_state();
  return true;
#else
  return false;
#endif
}

}  // namespace esphome::whirlpool
