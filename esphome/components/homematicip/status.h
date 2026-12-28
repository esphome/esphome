#pragma once

#include <cstdint>
#include <span>

namespace esphome::homematicip {

/// The bytes of a value in a status message. Each value has a type and a channel. Empty if it is not included, or comes
/// after one of an unknown type.
std::span<const uint8_t> find_value(std::span<const uint8_t> status, uint8_t type, uint8_t channel);

}  // namespace esphome::homematicip
