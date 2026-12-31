#include "appliance_data.h"

#include "esphome/core/hal.h"

namespace esphome::midea::ac {

template<typename T> static bool same(T a, T b) { return a == b; }
// NAN marks a value the appliance does not report; it never equals itself, so compare it explicitly
static bool same(float a, float b) { return a == b || (std::isnan(a) && std::isnan(b)); }

template<typename T> static void update(T &property, T value, bool &changed) {
  if (!same(property, value)) {
    property = value;
    changed = true;
  }
}

DecodeResult decode_status(const uint8_t *d, uint8_t size, ApplianceState &state) {
  // The data ends with the message counter and CRC, so a field at d[i] needs i + 3 bytes
  if (size < 19)
    return DecodeResult::DECODE_RESULT_TOO_SHORT;
  bool changed = false;
  update(state.status_valid, true, changed);
  update(state.fan_speed, static_cast<uint8_t>(d[3] & 0x7F), changed);
  update(state.follow_me, static_cast<bool>(d[8] & 0x80), changed);
  update(state.filter_alert, static_cast<bool>(d[13] & 0x20), changed);
  update(state.display_on, d[14] != 0x70, changed);
  update(state.error_code, d[16], changed);
  update(state.purifier, static_cast<bool>(d[9] & 0x20), changed);
  update(state.fahrenheit, static_cast<bool>(d[10] & 0x04), changed);
  update(state.independent_aux_heat, static_cast<bool>(d[8] & 0x40), changed);
  if (size >= 22)
    update(state.target_humidity, static_cast<uint8_t>(d[19] & 0x7F), changed);
  return changed ? DecodeResult::DECODE_RESULT_CHANGED : DecodeResult::DECODE_RESULT_UNCHANGED;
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
  bool changed = false;
  switch (group) {
    case MideaGroup::MIDEA_GROUP_1:
      update(state.compressor_frequency, static_cast<float>(d[4]), changed);
      update(state.compressor_target_frequency, static_cast<float>(d[5]), changed);
      update(state.compressor_current, static_cast<float>(d[7]), changed);
      update(state.compressor_voltage, static_cast<float>(d[8]), changed);
      update(state.indoor_coil_temperature, (static_cast<float>(d[11]) - 30.0f) * 0.5f, changed);
      update(state.outdoor_coil_temperature, (static_cast<float>(d[12]) - 50.0f) * 0.5f, changed);
      update(state.discharge_temperature, static_cast<float>(d[14]), changed);
      break;
    case MideaGroup::MIDEA_GROUP_2:
      update(state.indoor_fan_target_speed, static_cast<float>(d[4] * 8), changed);
      update(state.indoor_fan_speed, static_cast<float>(d[5] * 8), changed);
      update(state.water_pump, static_cast<int8_t>((d[8] & 0x10) != 0), changed);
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
      update(state.total_energy, total, changed);
      update(state.current_energy, current, changed);
      update(state.real_time_power, power, changed);
      break;
    }
    case MideaGroup::MIDEA_GROUP_5:
      // 0 means the unit has no humidity sensor
      update(state.indoor_humidity, d[4] != 0 ? static_cast<float>(d[4]) : NAN, changed);
      update(state.outdoor_fan_speed, static_cast<float>(d[8] * 8), changed);
      update(state.defrost, static_cast<int8_t>(d[10] != 0), changed);
      break;
    case MideaGroup::MIDEA_GROUP_7:
      update(state.outdoor_unit_power, static_cast<float>(d[10] | (d[11] << 8)), changed);
      break;
    case MideaGroup::MIDEA_GROUP_11:
      update(state.horizontal_louver_angle, angle(d[9]), changed);
      update(state.vertical_louver_angle, angle(d[12]), changed);
      break;
    default:
      break;
  }
  return changed ? DecodeResult::DECODE_RESULT_CHANGED : DecodeResult::DECODE_RESULT_UNCHANGED;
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
  // iECO: value[0] is the iECO number, value[1] the switch
  const uint8_t offset = prop == MideaProperty::MIDEA_PROPERTY_IECO ? 1 : 0;
  if (size <= offset)
    return false;
  switch (prop) {
    case MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY:
      decoded = value[0] == 2;
      break;
    case MideaProperty::MIDEA_PROPERTY_OUT_SILENT:
      decoded = value[0] == 3;
      break;
    default:
      decoded = value[offset] != 0;
      break;
  }
  return true;
}

uint8_t encode_property(MideaProperty prop, uint8_t value, uint8_t ieco_number, uint8_t *raw) {
  switch (prop) {
    case MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY:
      raw[0] = value ? 2 : 1;
      return 1;
    case MideaProperty::MIDEA_PROPERTY_OUT_SILENT:
      raw[0] = value ? 3 : 0;
      return 1;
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
