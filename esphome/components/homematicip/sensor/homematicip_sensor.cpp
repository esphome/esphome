#include "homematicip_sensor.h"

#include <cmath>

#include "esphome/core/helpers.h"

namespace esphome::homematicip {

static int32_t read_bits(std::span<const uint8_t> value, size_t begin, size_t end) {
  int32_t number = 0;
  for (size_t bit = begin; bit < end; bit++)
    number = number << 1 | (value[bit / 8] >> (7 - bit % 8) & 1);
  return number;
}

bool publish_number(sensor::Sensor *sensor, std::span<const uint8_t> value, uint8_t first_bit, uint8_t bits,
                    uint8_t exponent_bits, bool is_signed, float step, float offset) {
  const size_t end = first_bit + bits;
  if (value.size() * 8 < end)
    return false;
  int32_t steps = read_bits(value, first_bit, end);
  const int32_t highest = (1 << (is_signed ? bits - 1 : bits)) - 1;
  if (steps > highest)
    steps -= 1 << bits;
  // The highest two numbers, and for signed ones also the lowest, mean unknown or out of range. The frequency can have
  // the lowest one right after a power failure.
  if (steps >= highest - 1 || (is_signed && steps < -highest)) {
    sensor->publish_state(NAN);
    return false;
  }
  const int32_t exponent = read_bits(value, first_bit - exponent_bits, first_bit);
  sensor->publish_state(steps * step * pow10_int(exponent) + offset);
  return false;
}

}  // namespace esphome::homematicip
