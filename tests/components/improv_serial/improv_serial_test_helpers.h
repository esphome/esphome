#pragma once

#include <cstdint>
#include <vector>

#include <improv.h>

#include "esphome/core/helpers.h"

namespace esphome::improv_serial::test_helpers {

/// An Improv serial frame: header, payload and checksum, without the trailing newline.
inline std::vector<uint8_t> frame(improv::ImprovSerialType type, std::vector<uint8_t> payload) {
  payload.insert(payload.begin(), {'I', 'M', 'P', 'R', 'O', 'V', improv::IMPROV_SERIAL_VERSION, type,
                                   static_cast<uint8_t>(payload.size())});
  payload.push_back(sum_bytes(payload.data(), payload.size()));
  return payload;
}

}  // namespace esphome::improv_serial::test_helpers
