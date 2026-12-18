#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cstddef>
#include <cstdint>

namespace esphome::tflite_model_loader {

/// @brief Verify that the CRC32 of model data matches the expected value.
/// Always verifies: a CRC of 0 is compared like any other value, so a caller that has no
/// expected CRC must not call this.
bool verify_model_crc(const uint8_t *model_data, size_t length, uint32_t expected_crc);

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MICRO_HELPER
