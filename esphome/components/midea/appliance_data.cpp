#include "appliance_data.h"

#include "esphome/core/hal.h"

namespace esphome::midea::ac {

DecodeResult decode_status(const uint8_t *d, uint8_t size, ApplianceState &state) {
  // The data ends with the message counter and CRC, so a field at d[i] needs i + 3 bytes
  if (size < 19)
    return DecodeResult::DECODE_RESULT_TOO_SHORT;
  state.status_valid = true;
  state.fan_speed = d[3] & 0x7F;
  state.follow_me = d[8] & 0x80;
  state.filter_alert = d[13] & 0x20;
  state.display_on = d[14] != 0x70;
  state.error_code = d[16];
  state.purifier = d[9] & 0x20;
  state.fahrenheit = d[10] & 0x04;
  if (d[8] & 0x40) {
    state.aux_heat_mode = MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_AUX_ONLY;
  } else if (d[9] & 0x08) {
    state.aux_heat_mode = MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_AUX_HEAT;
  } else {
    state.aux_heat_mode = MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_OFF;
  }
  if (size >= 22)
    state.target_humidity = d[19] & 0x7F;
  return DecodeResult::DECODE_RESULT_OK;
}

static uint8_t bcd(uint8_t value) { return 10 * (value >> 4) + (value & 0x0F); }
static bool is_bcd(uint8_t value) { return (value >> 4) <= 9 && (value & 0x0F) <= 9; }
// Louver angles are 0-180 degrees; a larger value (0xF0 seen on a unit without an angle setting) is not an angle
static float angle(uint8_t value) { return value <= 180 ? static_cast<float>(value) : NAN; }
// Shortest reply that holds every field read from it, per group
static constexpr uint8_t GROUP_MIN_SIZES[] PROGMEM = {17, 11, 21, 13, 14, 15};
static_assert(sizeof(GROUP_MIN_SIZES) == static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT));

DecodeResult decode_group(MideaGroup group, const uint8_t *d, uint8_t size, MideaEnergyFormat energy_format,
                          ApplianceState &state) {
  if (size < progmem_read_byte(&GROUP_MIN_SIZES[static_cast<uint8_t>(group)]))
    return DecodeResult::DECODE_RESULT_TOO_SHORT;
  switch (group) {
    case MideaGroup::MIDEA_GROUP_1:
      state.compressor_frequency = d[4];
      state.compressor_target_frequency = d[5];
      state.compressor_current = d[7];
      state.compressor_voltage = d[8];
      state.indoor_coil_temperature = (static_cast<float>(d[11]) - 30.0f) * 0.5f;
      state.outdoor_coil_temperature = (static_cast<float>(d[12]) - 50.0f) * 0.5f;
      state.discharge_temperature = d[14];
      break;
    case MideaGroup::MIDEA_GROUP_2:
      state.indoor_fan_target_speed = d[4] * 8;
      state.indoor_fan_speed = d[5] * 8;
      state.water_pump = (d[8] & 0x10) != 0;
      break;
    case MideaGroup::MIDEA_GROUP_4: {
      float total, current, power;
      if (energy_format == MideaEnergyFormat::MIDEA_ENERGY_FORMAT_BINARY) {
        auto u32 = [d](uint8_t i) {
          return (static_cast<uint32_t>(d[i]) << 24) | (static_cast<uint32_t>(d[i + 1]) << 16) |
                 (static_cast<uint32_t>(d[i + 2]) << 8) | d[i + 3];
        };
        total = static_cast<float>(u32(4)) * 0.1f;
        current = static_cast<float>(u32(12)) * 0.1f;
        power = static_cast<float>((static_cast<uint32_t>(d[16]) << 16) | (static_cast<uint32_t>(d[17]) << 8) | d[18]) *
                0.1f;
      } else {
        // A nibble above 9 means the unit reports binary; decoding it as BCD would feed wrong energy totals
        for (uint8_t i = 4; i <= 18; ++i) {
          if (i >= 8 && i <= 11)  // not decoded; some units send other data here
            continue;
          if (!is_bcd(d[i])) {
            state.total_energy = state.current_energy = state.real_time_power = NAN;
            return DecodeResult::DECODE_RESULT_NOT_BCD;
          }
        }
        auto energy = [d](uint8_t i) {
          return 10000.0f * bcd(d[i]) + 100.0f * bcd(d[i + 1]) + bcd(d[i + 2]) + 0.01f * bcd(d[i + 3]);
        };
        total = energy(4);
        current = energy(12);
        power = 1000.0f * bcd(d[16]) + 10.0f * bcd(d[17]) + 0.1f * bcd(d[18]);
      }
      // All zero means the unit has no energy metering
      if (total == 0.0f && current == 0.0f && power == 0.0f)
        break;
      state.total_energy = total;
      state.current_energy = current;
      state.real_time_power = power;
      break;
    }
    case MideaGroup::MIDEA_GROUP_5:
      // 0 means the unit has no humidity sensor
      state.indoor_humidity = d[4] != 0 ? static_cast<float>(d[4]) : NAN;
      state.outdoor_fan_speed = d[8] * 8;
      state.defrost = d[10] != 0;
      break;
    case MideaGroup::MIDEA_GROUP_7:
      state.outdoor_unit_power = static_cast<float>(d[10] | (d[11] << 8));
      break;
    case MideaGroup::MIDEA_GROUP_11:
      state.horizontal_louver_angle = angle(d[9]);
      state.vertical_louver_angle = angle(d[12]);
      break;
    default:
      break;
  }
  return DecodeResult::DECODE_RESULT_OK;
}

bool next_property(const uint8_t *&it, const uint8_t *end, PropertyEntry &entry) {
  // ID (little endian), result, value size, value
  if (end - it < 4 || end - it < 4 + it[3])
    return false;
  entry.id = it[0] | (it[1] << 8);
  entry.result = it[2];
  entry.size = it[3];
  entry.value = it + 4;
  it += 4 + entry.size;
  return true;
}

bool decode_property(MideaProperty prop, const uint8_t *value, uint8_t size, uint8_t &decoded) {
  if (size == 0)
    return false;
  switch (prop) {
    case MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY:
      decoded = value[0] == 2;
      break;
    case MideaProperty::MIDEA_PROPERTY_OUT_SILENT:
      decoded = value[0] == 3;
      break;
    case MideaProperty::MIDEA_PROPERTY_IECO:
      // value[0] is the iECO number, value[1] the switch
      if (size < 2)
        return false;
      decoded = value[1] != 0;
      break;
    case MideaProperty::MIDEA_PROPERTY_CASCADE:
    case MideaProperty::MIDEA_PROPERTY_FRESH_AIR:
      // value[0] is the on flag, value[1] the setting, which is not needed while the flag is clear
      if (value[0] && size < 2)
        return false;
      decoded = value[0] ? value[1] : 0;
      break;
    case MideaProperty::MIDEA_PROPERTY_BREEZELESS:
    case MideaProperty::MIDEA_PROPERTY_SELF_CLEAN:
    case MideaProperty::MIDEA_PROPERTY_JET_COOL:
    case MideaProperty::MIDEA_PROPERTY_SOUND:
      decoded = value[0] != 0;
      break;
    default:
      decoded = value[0];
      break;
  }
  return true;
}

static constexpr uint8_t SWING_ANGLE_VALUES[] PROGMEM = {0, 1, 25, 50, 75, 100};
static constexpr uint8_t CASCADE_VALUES[] PROGMEM = {0, 1, 2};
static constexpr uint8_t FRESH_AIR_VALUES[] PROGMEM = {0, 40, 60, 80, 100};
static constexpr uint8_t RATE_SELECT_2_VALUES[] PROGMEM = {100, 75, 50};
static constexpr uint8_t RATE_SELECT_5_VALUES[] PROGMEM = {100, 80, 60, 40, 20, 1};
static constexpr uint8_t BREEZE_CONTROL_VALUES[] PROGMEM = {1, 2, 3, 4};
static constexpr uint8_t BREEZE_AWAY_DIRECTION_VALUES[] PROGMEM = {0, 2, 3};

OptionValues select_options(MideaProperty prop, uint8_t rate_select_levels) {
  switch (prop) {
    case MideaProperty::MIDEA_PROPERTY_SWING_UD_ANGLE:
    case MideaProperty::MIDEA_PROPERTY_SWING_LR_ANGLE:
      return {SWING_ANGLE_VALUES, sizeof(SWING_ANGLE_VALUES)};
    case MideaProperty::MIDEA_PROPERTY_CASCADE:
      return {CASCADE_VALUES, sizeof(CASCADE_VALUES)};
    case MideaProperty::MIDEA_PROPERTY_FRESH_AIR:
      return {FRESH_AIR_VALUES, sizeof(FRESH_AIR_VALUES)};
    case MideaProperty::MIDEA_PROPERTY_RATE_SELECT:
      if (rate_select_levels == 2)
        return {RATE_SELECT_2_VALUES, sizeof(RATE_SELECT_2_VALUES)};
      return {RATE_SELECT_5_VALUES, sizeof(RATE_SELECT_5_VALUES)};
    case MideaProperty::MIDEA_PROPERTY_BREEZE_CONTROL:
      return {BREEZE_CONTROL_VALUES, sizeof(BREEZE_CONTROL_VALUES)};
    case MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY_DIRECTION:
      return {BREEZE_AWAY_DIRECTION_VALUES, sizeof(BREEZE_AWAY_DIRECTION_VALUES)};
    default:
      return {nullptr, 0};
  }
}

uint8_t option_value(OptionValues options, uint8_t index) { return progmem_read_byte(options.values + index); }

int8_t find_option(MideaProperty prop, OptionValues options, uint8_t value) {
  const bool nearest = prop == MideaProperty::MIDEA_PROPERTY_SWING_UD_ANGLE ||
                       prop == MideaProperty::MIDEA_PROPERTY_SWING_LR_ANGLE ||
                       prop == MideaProperty::MIDEA_PROPERTY_FRESH_AIR;
  int8_t best = -1;
  int best_diff = nearest ? 256 : 1;
  for (uint8_t idx = 0; idx < options.size; ++idx) {
    const uint8_t option = option_value(options, idx);
    if (option == 0 && value != 0)  // 0 is off: a low value is still on
      continue;
    const int diff = option > value ? option - value : value - option;
    if (diff < best_diff) {
      best = static_cast<int8_t>(idx);
      best_diff = diff;
    }
  }
  return best;
}

uint8_t encode_property(MideaProperty prop, uint8_t value, uint8_t ieco_number, uint8_t *raw) {
  switch (prop) {
    case MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY:
      raw[0] = value ? 2 : 1;
      return 1;
    case MideaProperty::MIDEA_PROPERTY_OUT_SILENT:
      raw[0] = value ? 3 : 0;
      return 1;
    case MideaProperty::MIDEA_PROPERTY_CASCADE:
      raw[0] = value ? 1 : 0;
      raw[1] = value;
      return 2;
    case MideaProperty::MIDEA_PROPERTY_FRESH_AIR:
      raw[0] = value ? 1 : 0;
      raw[1] = value;
      raw[2] = 0xFF;
      return 3;
    case MideaProperty::MIDEA_PROPERTY_IECO:
      // iECO frame, number, switch, then 10 reserved bytes
      raw[1] = ieco_number;
      raw[2] = value ? 1 : 0;
      return MAX_PROPERTY_SIZE;
    default:
      raw[0] = value;
      return 1;
  }
}

}  // namespace esphome::midea::ac
