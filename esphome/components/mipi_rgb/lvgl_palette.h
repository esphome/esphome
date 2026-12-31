#pragma once

#if defined(USE_RP2) || defined(USE_HOST)
#include "fixed_palette.h"
#include <cstdint>
#include <type_traits>

namespace esphome::mipi_rgb::adaptive {

// Use the same RGB565 distance as the palette generator. Red and blue
// have half the resolution of green.
struct RGB {
  int r, g, b;

  static constexpr RGB unpack(uint16_t key) { return {key >> 11, (key >> 5) & 63, key & 31}; }
  constexpr RGB operator-(RGB rhs) const { return {r - rhs.r, g - rhs.g, b - rhs.b}; }
  constexpr int dot(RGB rhs) const { return 4 * r * rhs.r + g * rhs.g + 4 * b * rhs.b; }
};

// PIO reads the colour from the upper half of each SRAM word.
constexpr uint8_t nearest(const uint32_t *palette, RGB target) {
  int best = INT32_MAX;
  uint8_t result = 0;
  for (unsigned i = 0; i < 256; i++) {
    const RGB diff = target - RGB::unpack(palette[i] >> 16);
    const int distance = diff.dot(diff);
    if (distance < best) {
      result = i;
      best = distance;
      if (distance == 0)
        break;
    }
  }
  return result;
}

struct Mix {
  uint8_t first, second, coverage;
};

constexpr Mix match(const uint32_t *palette, uint16_t key) {
  const RGB target = RGB::unpack(key);
  const uint8_t first = nearest(palette, target);
  if ((palette[first] >> 16) == key)
    return {first, first, 0};

  // Look beyond the target for a partner, then project onto the line between
  // the two colours. The nearest endpoint always covers at least half the tile.
  const RGB base = RGB::unpack(palette[first] >> 16);
  const uint8_t second = nearest(palette, target - (base - target));
  const RGB delta = RGB::unpack(palette[second] >> 16) - base;
  const int length = delta.dot(delta);
  const int projection = (target - base).dot(delta);
  if (projection <= 0)
    return {first, first, 0};
  return {first, second, static_cast<uint8_t>((16 * projection + length / 2) / length)};
}

// One cache per immutable palette. Hash the 16-bit colour into 512 slots.
// A zero tag means empty. Cache the mix, never the position-dependent pixel.
template<bool DITHER> class IndexCache {
 public:
  uint8_t index(const uint32_t *palette, uint32_t key, int x, int y) {
    auto &entry = this->entries_[(key * 2654435761u) >> 23];
    if constexpr (DITHER) {
      if (entry.tag != key + 1)
        entry = {key + 1, match(palette, key)};
      const auto &mix = entry.mix;
      return fixed::BAYER[y & 3][x & 3] < mix.coverage ? mix.second : mix.first;
    } else {
      if ((entry >> 8) != key + 1)
        entry = ((key + 1) << 8) | nearest(palette, RGB::unpack(key));
      return static_cast<uint8_t>(entry);
    }
  }

 protected:
  struct Entry {
    uint32_t tag;
    Mix mix;
  };
  std::conditional_t<DITHER, Entry, uint32_t> entries_[512]{};
};

}  // namespace esphome::mipi_rgb::adaptive
#endif  // USE_RP2 || USE_HOST
