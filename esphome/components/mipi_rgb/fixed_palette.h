#pragma once

#if defined(USE_RP2) || defined(USE_HOST)
#include <cstdint>

namespace esphome::mipi_rgb::fixed {

// Six levels per channel, expressed in the panel's RGB565 colour space.
constexpr uint8_t RB[] = {0, 6, 12, 19, 25, 31};
constexpr uint8_t GREEN[] = {0, 12, 25, 38, 51, 63};
// Extra neutral levels. The six cube greys already occupy indices 0, 43, ..., 215.
constexpr uint8_t GREYS[] = {2,  3,  5,  6,  8,  9,  11, 13, 14, 15, 17, 18, 20, 22, 23, 24, 26, 28, 29, 31,
                             32, 34, 35, 37, 39, 40, 41, 43, 45, 46, 48, 49, 50, 52, 54, 55, 57, 58, 60, 61};

constexpr uint16_t colour(unsigned index) {
  if (index < 216)
    return (RB[index / 36] << 11) | (GREEN[index / 6 % 6] << 5) | RB[index % 6];
  const unsigned grey = GREYS[index - 216];
  return ((grey >> 1) << 11) | (grey << 5) | (grey >> 1);
}

// Quantise once at compile time. Thresholds are midpoints of 16 equal intervals.
constexpr uint8_t level(unsigned value, const uint8_t *levels, unsigned threshold) {
  unsigned low = 0;
  while (low < 5 && value >= levels[low + 1])
    low++;
  if (low == 5)
    return low;
  return low + ((value - levels[low]) * 32 >= threshold * (levels[low + 1] - levels[low]));
}

struct Tables {
  uint8_t rb[17][32]{};
  uint8_t green[17][64]{};
  uint8_t grey[64]{};

  constexpr Tables() {
    for (unsigned t = 0; t <= 16; t++) {
      const unsigned threshold = t == 16 ? 16 : 2 * t + 1;
      for (unsigned v = 0; v < 32; v++)
        this->rb[t][v] = level(v, RB, threshold);
      for (unsigned v = 0; v < 64; v++)
        this->green[t][v] = level(v, GREEN, threshold);
    }
    for (unsigned v = 0; v < 64; v++) {
      // All channels must agree at five bits. Otherwise a missing near-black
      // shade can match saturated green, which also has zero red and blue.
      for (unsigned i = 0; i < 256; i++) {
        const unsigned c = colour(i);
        if ((c >> 11) == (v >> 1) && ((c >> 6) & 31) == (v >> 1) && (c & 31) == (v >> 1)) {
          this->grey[v] = i;
          if (((c >> 5) & 63) == v)
            break;
        }
      }
    }
  }
};

inline constexpr Tables TABLES{};
constexpr uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

template<bool DITHER> constexpr uint8_t index(uint16_t key, unsigned x, unsigned y) {
  const unsigned r = key >> 11;
  const unsigned g = (key >> 5) & 63;
  const unsigned b = key & 31;
  if (r == b && r == (g >> 1))
    return TABLES.grey[g];
  const unsigned t = DITHER ? BAYER[y & 3][x & 3] : 16;
  return TABLES.rb[t][r] * 36 + TABLES.green[t][g] * 6 + TABLES.rb[t][b];
}

}  // namespace esphome::mipi_rgb::fixed
#endif  // USE_RP2 || USE_HOST
