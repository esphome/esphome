#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The part of the ESP32 ROM's inflate decoder that the loader uses. It reads a zlib stream of one stored block.

struct tinfl_decompressor {
  uint32_t state;
};

enum tinfl_status {
  TINFL_STATUS_FAILED = -1,
  TINFL_STATUS_DONE = 0,
  TINFL_STATUS_HAS_MORE_OUTPUT = 2,
};

enum {
  TINFL_FLAG_PARSE_ZLIB_HEADER = 1,
  TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF = 4,
};

inline void tinfl_init(tinfl_decompressor *state) { state->state = 0; }

inline tinfl_status tinfl_decompress(tinfl_decompressor * /*state*/, const uint8_t *in, size_t *in_size,
                                     uint8_t * /*out_start*/, uint8_t *out, size_t *out_size, uint32_t /*flags*/) {
  static constexpr size_t HEADER_SIZE = 7;  // zlib header, block type, length and its complement
  const size_t capacity = *out_size;
  *out_size = 0;
  if (*in_size < HEADER_SIZE || in[0] != 0x78 || in[2] != 0x01)
    return TINFL_STATUS_FAILED;
  const size_t length = in[3] | in[4] << 8;
  if (*in_size < HEADER_SIZE + length)
    return TINFL_STATUS_FAILED;
  *out_size = std::min(length, capacity);
  memcpy(out, in + HEADER_SIZE, *out_size);
  return length > capacity ? TINFL_STATUS_HAS_MORE_OUTPUT : TINFL_STATUS_DONE;
}
