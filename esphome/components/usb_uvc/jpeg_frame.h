#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::usb_uvc {

/// How many bytes after the JPEG end marker a camera may add to a frame (padding or alignment)
static constexpr size_t MAX_JPEG_TRAILING_BYTES = 32;

/// A frame that lost packets on the bus, or that the camera cut short, lacks the JPEG start or end marker.
/// The end marker cannot appear inside the image data, so it is looked for only near the end of the frame.
inline bool is_complete_jpeg(const uint8_t *data, size_t length) {
  if (length < 4 || data[0] != 0xFF || data[1] != 0xD8)
    return false;
  const size_t lowest = length - 2 > MAX_JPEG_TRAILING_BYTES + 2 ? length - 2 - MAX_JPEG_TRAILING_BYTES : 2;
  for (size_t i = length - 1; i-- > lowest;) {
    if (data[i] == 0xFF && data[i + 1] == 0xD9)
      return true;
  }
  return false;
}

}  // namespace esphome::usb_uvc
