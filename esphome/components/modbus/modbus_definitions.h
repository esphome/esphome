#pragma once

#include "esphome/components/modbus_base/modbus_definitions.h"

// Keeps the old modbus:: names working for external components and lambdas.
namespace esphome::modbus {
using namespace esphome::modbus_base;
}  // namespace esphome::modbus
