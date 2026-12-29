#pragma once

#include "esphome/components/modbus/modbus_definitions.h"
#include "esphome/components/modbus_base/modbus_helpers.h"

// Keeps the old modbus::helpers names working for external components and lambdas. The deprecated overloads that
// take a modbus_base::helpers type stay there, where argument-dependent lookup finds them.
namespace esphome::modbus::helpers {
using namespace esphome::modbus_base::helpers;

// Remove before 2027.2.0
ESPDEPRECATED("Use server_pdu_payload() on the response PDU instead. Removed in 2027.2.0", "2026.8.0")
inline uint8_t server_frame_data_offset(const uint8_t *frame, size_t size) {
  if (size < 2)
    return 0;
  switch (static_cast<FunctionCode>(frame[1])) {
    case FunctionCode::READ_COILS:
    case FunctionCode::READ_DISCRETE_INPUTS:
    case FunctionCode::READ_HOLDING_REGISTERS:
    case FunctionCode::READ_INPUT_REGISTERS:
      return 3;  // address(1) + function(1) + byte count(1) + data + CRC(2)
    default:
      return 2;
  }
}

// Remove before 2027.2.0
ESPDEPRECATED("Use bit_from_packed() instead. Removed in 2027.2.0", "2026.8.0")
inline bool coil_from_vector(int coil, std::span<const uint8_t> data) { return bit_from_packed(coil, data); }

}  // namespace esphome::modbus::helpers
