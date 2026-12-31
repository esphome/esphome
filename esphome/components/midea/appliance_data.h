#pragma once

#include <cmath>
#include <cstdint>

// Decoding of the replies MideaUART does not parse. Kept free of MideaUART, so it also builds for the unit tests.

namespace esphome::midea::ac {

// Offsets below follow the payload layout documented by mill1000/midea-msmart (msmart/device/AC/command.py):
// byte 0 is the message ID (0xC0, 0xC1), the last byte is the CRC8 and the one before it the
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

/// How group 4 encodes energy values; differs between models
enum class MideaEnergyFormat : uint8_t {
  MIDEA_ENERGY_FORMAT_BCD = 0,
  MIDEA_ENERGY_FORMAT_BINARY,
};

/// Values MideaUART does not track. Floats are NAN and tri-state flags -1 until reported.
struct ApplianceState {
  // 0xC0 status
  uint8_t error_code{0};
  bool status_valid{false};
  bool filter_alert{false};
  bool display_on{false};
  bool follow_me{false};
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
  int8_t water_pump{-1};
  // Group 4
  float total_energy{NAN};
  float current_energy{NAN};
  float real_time_power{NAN};
  // Group 5
  float indoor_humidity{NAN};
  float outdoor_fan_speed{NAN};
  int8_t defrost{-1};
  // Group 7
  float outdoor_unit_power{NAN};
  // Group 11
  float horizontal_louver_angle{NAN};
  float vertical_louver_angle{NAN};
};

enum class DecodeResult : uint8_t {
  DECODE_RESULT_UNCHANGED,
  DECODE_RESULT_CHANGED,
  DECODE_RESULT_TOO_SHORT,  // the reply is in a layout this code does not know; the state is left alone
  DECODE_RESULT_NOT_BCD,    // energy bytes that are not BCD; the energy values are now unknown
};

/// `data` is the whole payload, with the message counter and CRC at its end
DecodeResult decode_status(const uint8_t *data, uint8_t size, ApplianceState &state);
DecodeResult decode_group(MideaGroup group, const uint8_t *data, uint8_t size, MideaEnergyFormat energy_format,
                          ApplianceState &state);

}  // namespace esphome::midea::ac
