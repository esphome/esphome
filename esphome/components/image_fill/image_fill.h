#pragma once

// The pixel conversion and sampling of an image input, for any model runtime. It needs no
// runtime header, so it is unit tested on the host.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace esphome::image_fill {

/// A pixel value after inversion (on the 0-255 scale) and normalization.
inline float normalized_value(uint8_t value, bool invert, float mean, float std_dev) {
  const float pixel = invert ? 255.0f - static_cast<float>(value) : static_cast<float>(value);
  return (pixel - mean) / std_dev;
}

/// `value` in the units of the tensor, clamped to the range of its integer type and not yet rounded,
/// for a runtime that rounds its own way.
inline float scaled_value(float value, float scale, int zero_point, int min_value, int max_value) {
  // Saturate before rounding, as a very small scale gives a value that does not fit an integer.
  return std::clamp(value / (scale != 0.0f ? scale : 1.0f), static_cast<float>(min_value - zero_point),
                    static_cast<float>(max_value - zero_point));
}

/// The quantized form of `value`, rounded and clamped as TFLite's quantize kernel does.
inline int quantized_value(float value, float scale, int zero_point, int min_value, int max_value) {
  // The zero point is added after rounding.
  return static_cast<int>(std::lround(scaled_value(value, scale, zero_point, min_value, max_value))) + zero_point;
}

/// Gray level of an RGB888 pixel (Rec. 601 weights, integer arithmetic).
inline uint8_t luminance(const uint8_t *rgb) {
  return static_cast<uint8_t>((77 * rgb[0] + 150 * rgb[1] + 29 * rgb[2] + 128) >> 8);
}

/// Write each element of a width x height tensor through the lookup table, sampling the RGB888 frame with
/// nearest-neighbour scaling. A gray tensor has one element per pixel, a colour one three, swapped for BGR.
template<typename T>
void fill_from_frame(T *dst, const T *lut, const uint8_t *src, int frame_width, int frame_height, int width, int height,
                     bool gray, bool swap) {
  // The source column steps with an integer step and a carry, and is the same column as x * frame_width / width.
  const size_t column_step = static_cast<size_t>(frame_width / width);
  const int column_carry = frame_width % width;
  size_t pixel = 0;
  for (int y = 0; y < height; y++) {
    const uint8_t *row = src + static_cast<size_t>(y) * frame_height / height * frame_width * 3;
    size_t source_x = 0;
    int remainder = 0;
    for (int x = 0; x < width; x++, pixel++) {
      const uint8_t *rgb = row + source_x * 3;
      if (gray) {
        dst[pixel] = lut[luminance(rgb)];
      } else {
        dst[pixel * 3] = lut[rgb[swap ? 2 : 0]];
        dst[pixel * 3 + 1] = lut[rgb[1]];
        dst[pixel * 3 + 2] = lut[rgb[swap ? 0 : 2]];
      }
      source_x += column_step;
      remainder += column_carry;
      if (remainder >= width) {
        remainder -= width;
        source_x++;
      }
    }
  }
}

}  // namespace esphome::image_fill
