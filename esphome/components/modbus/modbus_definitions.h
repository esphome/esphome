#pragma once

#include "esphome/components/modbus_base/modbus_definitions.h"

// Keeps the old modbus:: names working for external components and lambdas.
namespace esphome::modbus {
using namespace esphome::modbus_base;

// Remove before 2027.2.0
using ModbusFunctionCode ESPDEPRECATED("Use modbus::FunctionCode instead. Removed in 2027.2.0",
                                       "2026.8.0") = FunctionCode;

// Remove before 2027.2.0
using ModbusRegisterType ESPDEPRECATED("Use modbus::EntityType instead. Removed in 2027.2.0", "2026.8.0") = EntityType;

// Remove before 2027.2.0
using ModbusExceptionCode ESPDEPRECATED("Use modbus::ExceptionCode instead. Removed in 2027.2.0",
                                        "2026.8.0") = ExceptionCode;

}  // namespace esphome::modbus
