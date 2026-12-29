#pragma once

#include "esphome/components/modbus_base/modbus_definitions.h"

// Keeps the old modbus:: names working for external components and lambdas. Names are forwarded one by one: a
// using-directive would also make modbus_base::helpers visible, so an unqualified helpers:: in a lambda would be
// ambiguous with modbus::helpers.
namespace esphome::modbus {
using modbus_base::BROADCAST_ADDRESS;
using modbus_base::ExceptionCode;
using modbus_base::EntityType;
using modbus_base::FUNCTION_CODE_EXCEPTION_MASK;
using modbus_base::FUNCTION_CODE_MASK;
using modbus_base::FUNCTION_CODE_USER_DEFINED_SPACE_1_END;
using modbus_base::FUNCTION_CODE_USER_DEFINED_SPACE_1_INIT;
using modbus_base::FUNCTION_CODE_USER_DEFINED_SPACE_2_END;
using modbus_base::FUNCTION_CODE_USER_DEFINED_SPACE_2_INIT;
using modbus_base::FunctionCode;
using modbus_base::MAX_FRAME_SIZE;
using modbus_base::MAX_NUM_OF_COILS_TO_READ;
using modbus_base::MAX_NUM_OF_COILS_TO_WRITE;
using modbus_base::MAX_NUM_OF_DISCRETE_INPUTS_TO_READ;
using modbus_base::MAX_NUM_OF_FIFO_VALUES;
using modbus_base::MAX_NUM_OF_REGISTERS_TO_READ;
using modbus_base::MAX_NUM_OF_REGISTERS_TO_WRITE;
using modbus_base::MAX_NUM_OF_REGISTERS_TO_WRITE_RW;
using modbus_base::MAX_PDU_SIZE;
using modbus_base::MAX_RAW_SIZE;
using modbus_base::MIN_FRAME_SIZE;
using modbus_base::MIN_PDU_SIZE;
using modbus_base::MutablePackedBits;
using modbus_base::operator==;
using modbus_base::operator!=;
using modbus_base::packed_bit_bytes;
using modbus_base::PackedBits;
using modbus_base::READ_PDU_SIZE;
using modbus_base::WRITE_MULTIPLE_HEADER_SIZE;
using modbus_base::WRITE_SINGLE_PDU_SIZE;

// Remove before 2027.2.0
using ModbusFunctionCode ESPDEPRECATED("Use modbus::FunctionCode instead. Removed in 2027.2.0",
                                       "2026.8.0") = FunctionCode;

// Remove before 2027.2.0
using ModbusRegisterType ESPDEPRECATED("Use modbus::EntityType instead. Removed in 2027.2.0", "2026.8.0") = EntityType;

// Remove before 2027.2.0
using ModbusExceptionCode ESPDEPRECATED("Use modbus::ExceptionCode instead. Removed in 2027.2.0",
                                        "2026.8.0") = ExceptionCode;

}  // namespace esphome::modbus
