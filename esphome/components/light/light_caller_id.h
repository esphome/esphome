#pragma once

#include <cstdint>

namespace esphome::light {

enum class LightCallerId : uint8_t {
  LIGHT_CALLER_ID_NONE = 0,
  LIGHT_CALLER_ID_ZIGBEE = 1,
};

}  // namespace esphome::light
