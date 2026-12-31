#pragma once

#include <span>

#include "esphome/components/sensor/sensor.h"

namespace esphome::homematicip {

/// Publishes a number of up to 24 bits from the bytes of a value, if there are any. A decimal exponent can be just
/// before it. Returns false, as no command waits for it.
bool publish_number(sensor::Sensor *sensor, std::span<const uint8_t> value, uint8_t first_bit, uint8_t bits,
                    uint8_t exponent_bits, bool is_signed, float step, float offset);

}  // namespace esphome::homematicip
