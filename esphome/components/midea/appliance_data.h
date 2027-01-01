#pragma once

#include <cmath>
#include <cstdint>

// Decoding of the replies MideaUART does not parse. Kept free of MideaUART, so it also builds for the unit tests.

namespace esphome::midea::ac {

// Offsets below follow the payload layout documented by mill1000/midea-msmart (msmart/device/AC/command.py):
// byte 0 is the message ID (0xC0, 0xC1, 0xB0, 0xB1), the last byte is the CRC8 and the one before it the
// message counter.

/// Optional C1 group data reports. Each is polled only when an entity that needs it is configured.
enum class MideaGroup : uint8_t {
  MIDEA_GROUP_1 = 0,   // compressor and refrigerant circuit
  MIDEA_GROUP_2 = 1,   // indoor fan and condensate pump
  MIDEA_GROUP_4 = 2,   // energy
  MIDEA_GROUP_5 = 3,   // indoor humidity, outdoor fan, defrost
  MIDEA_GROUP_7 = 4,   // outdoor unit power
  MIDEA_GROUP_11 = 5,  // louver angles
  MIDEA_GROUP_COUNT = 6,
};

/// B0/B1 properties. Each is polled only when an entity that needs it is configured.
enum class MideaProperty : uint8_t {
  MIDEA_PROPERTY_SWING_UD_ANGLE = 0,
  MIDEA_PROPERTY_SWING_LR_ANGLE,
  MIDEA_PROPERTY_BREEZELESS,
  MIDEA_PROPERTY_SELF_CLEAN,
  MIDEA_PROPERTY_BREEZE_AWAY,
  MIDEA_PROPERTY_BREEZE_CONTROL,
  MIDEA_PROPERTY_RATE_SELECT,
  MIDEA_PROPERTY_FRESH_AIR,
  MIDEA_PROPERTY_BREEZE_AWAY_DIRECTION,
  MIDEA_PROPERTY_CASCADE,
  MIDEA_PROPERTY_JET_COOL,
  MIDEA_PROPERTY_OUT_SILENT,
  MIDEA_PROPERTY_IECO,
  MIDEA_PROPERTY_SOUND,
  MIDEA_PROPERTY_COUNT,
};

/// Auxiliary heater modes, in the order of the aux heat select options
enum class MideaAuxHeatMode : uint8_t {
  MIDEA_AUX_HEAT_MODE_OFF = 0,
  MIDEA_AUX_HEAT_MODE_AUX_HEAT,
  MIDEA_AUX_HEAT_MODE_AUX_ONLY,
};

/// How group 4 encodes energy values; differs between models
enum class MideaEnergyFormat : uint8_t {
  MIDEA_ENERGY_FORMAT_BCD = 0,
  MIDEA_ENERGY_FORMAT_BINARY,
};

/// Values MideaUART does not track. Floats are NAN until reported.
struct ApplianceState {
  // 0xC0 status
  uint8_t fan_speed{0};  // raw: 1-100 percent, 102 auto
  uint8_t error_code{0};
  uint8_t target_humidity{0};
  bool status_valid{false};
  bool filter_alert{false};
  bool display_on{false};
  bool follow_me{false};
  bool purifier{false};
  bool fahrenheit{false};
  MideaAuxHeatMode aux_heat_mode{MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_OFF};
  // Group 1
  float compressor_frequency{NAN};
  float compressor_target_frequency{NAN};
  float compressor_current{NAN};
  float compressor_voltage{NAN};
  float indoor_coil_temperature{NAN};
  float outdoor_coil_temperature{NAN};
  float discharge_temperature{NAN};
  // Group 2
  float indoor_fan_speed{NAN};
  float indoor_fan_target_speed{NAN};
  bool water_pump{false};
  // Group 4
  float total_energy{NAN};
  float current_energy{NAN};
  float real_time_power{NAN};
  // Group 5
  float indoor_humidity{NAN};
  float outdoor_fan_speed{NAN};
  bool defrost{false};
  // Group 7
  float outdoor_unit_power{NAN};
  // Group 11
  float horizontal_louver_angle{NAN};
  float vertical_louver_angle{NAN};
};

enum class DecodeResult : uint8_t {
  DECODE_RESULT_OK,
  DECODE_RESULT_TOO_SHORT,  // the reply is in a layout this code does not know; the state is left alone
  DECODE_RESULT_NOT_BCD,    // energy bytes that are not BCD; the energy values are now unknown
};

/// `data` is the whole payload, with the message counter and CRC at its end
DecodeResult decode_status(const uint8_t *data, uint8_t size, ApplianceState &state);
DecodeResult decode_group(MideaGroup group, const uint8_t *data, uint8_t size, MideaEnergyFormat energy_format,
                          ApplianceState &state);

/// One entry of a B0/B1 reply
struct PropertyEntry {
  const uint8_t *value;
  uint16_t id;
  uint8_t result;
  uint8_t size;  // of the value
};

/// Read the entry at `it` and move `it` past it; false when no whole entry is left before `end`
bool next_property(const uint8_t *&it, const uint8_t *end, PropertyEntry &entry);
/// False when the value is too short for the property; `decoded` is then left alone
bool decode_property(MideaProperty prop, const uint8_t *value, uint8_t size, uint8_t &decoded);
/// Values of a select's options in option order, in flash
struct OptionValues {
  const uint8_t *values;
  uint8_t size;
};
/// The options of the select for a property; rate select has 2 or 5 levels
OptionValues select_options(MideaProperty prop, uint8_t rate_select_levels);
uint8_t option_value(OptionValues options, uint8_t index);
/// Index of the option for a reported value, -1 if none. Angles and fresh air speeds take the nearest one, as they
/// can be set to values between the options, e.g. from the remote.
int8_t find_option(MideaProperty prop, OptionValues options, uint8_t value);
/// Longest value encode_property() writes
static constexpr uint8_t MAX_PROPERTY_SIZE = 13;
/// Write the value a 0xB0 request carries to `raw`, which must be zeroed, and return its size
uint8_t encode_property(MideaProperty prop, uint8_t value, uint8_t ieco_number, uint8_t *raw);

}  // namespace esphome::midea::ac
