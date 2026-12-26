#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "esphome/components/homematicip/frame.h"

namespace esphome::homematicip::testing {

using Bytes = std::vector<uint8_t>;

// Made up
static constexpr Key NETWORK_KEY{0x7E, 0x1C, 0x93, 0xA0, 0x5B, 0xD2, 0x46, 0x8F,
                                 0x0E, 0x39, 0xC7, 0x61, 0x4D, 0xB8, 0xF2, 0x25};
static constexpr uint32_t ACCESS_POINT = 0x123456;
static constexpr uint32_t DEVICE = ACCESS_POINT + 1;

inline Bytes to_packet(const Frame &frame) {
  uint8_t buffer[Frame::MAX_SIZE];
  const auto packet = frame.encode(buffer);
  return {packet.begin(), packet.end()};
}

}  // namespace esphome::homematicip::testing
