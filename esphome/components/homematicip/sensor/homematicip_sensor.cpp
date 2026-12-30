#include "homematicip_sensor.h"

namespace esphome::homematicip {

bool publish_number(sensor::Sensor *sensor, std::span<const uint8_t> value, uint8_t first_bit, uint8_t bits,
                    bool is_signed, float step, float offset) {
  const size_t end = first_bit + bits;
  if (value.size() * 8 < end)
    return false;
  uint32_t number = 0;
  for (size_t bit = first_bit; bit < end; bit++)
    number = number << 1 | (value[bit / 8] >> (7 - bit % 8) & 1);
  const uint8_t unused = 32 - bits;
  float steps = number;
  if (is_signed)
    steps = static_cast<int32_t>(number << unused) >> unused;
  sensor->publish_state(steps * step + offset);
  return false;
}

}  // namespace esphome::homematicip
