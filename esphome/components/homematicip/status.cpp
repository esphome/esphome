#include "status.h"

#include <cstddef>
#include <iterator>

#include "esphome/core/hal.h"

namespace esphome::homematicip {

// A status message starts with its type, a sequence number, flags and the signal strength. Then come the values. A type
// or channel that all of them share is given once.
static constexpr size_t HEADER_SIZE = 4;
static constexpr uint8_t FORMAT_MASK = 0x03;  // Of the flags
static constexpr uint8_t FORMAT_ONE_CHANNEL = 1;
static constexpr uint8_t FORMAT_ONE_TYPE = 2;
// Bytes of a value by its type, 0 if not known
static constexpr uint8_t VALUE_SIZES[] PROGMEM = {2, 3, 1, 1, 3, 0, 1, 0, 1, 10, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 3};

std::span<const uint8_t> find_value(std::span<const uint8_t> status, uint8_t type, uint8_t channel) {
  if (status.size() <= HEADER_SIZE)
    return {};
  const uint8_t format = status[2] & FORMAT_MASK;
  if (format > FORMAT_ONE_TYPE)  // Format 3 is not defined
    return {};
  const bool is_one_type = format == FORMAT_ONE_TYPE, is_one_channel = format == FORMAT_ONE_CHANNEL;
  size_t i = is_one_type || is_one_channel ? HEADER_SIZE + 1 : HEADER_SIZE;
  while (i + 1 < status.size()) {
    const uint8_t value_type = status[is_one_type ? HEADER_SIZE : i++];
    const uint8_t value_channel = status[is_one_channel ? HEADER_SIZE : i++];
    const size_t size = value_type < std::size(VALUE_SIZES) ? progmem_read_byte(&VALUE_SIZES[value_type]) : 0;
    if (size == 0 || i + size > status.size())
      break;
    if (value_type == type && value_channel == channel)
      return status.subspan(i, size);
    i += size;
  }
  return {};
}

}  // namespace esphome::homematicip
