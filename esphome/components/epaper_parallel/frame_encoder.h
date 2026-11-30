#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::epaper_parallel {

// Bytes in one waveform phase: 16 target levels by 16 source levels, 2 bits each
static constexpr size_t PHASE_BYTES = 64;
static constexpr uint8_t COMMAND_DARKEN = 1;
static constexpr uint8_t COMMAND_LIGHTEN = 2;

// One step of an update: a run of frames that all use one command, or the phases of a waveform
struct Pass {
  const uint8_t *phases;  // PHASE_BYTES per phase, nullptr for a single command
  uint8_t count;
  uint8_t command;  // without phases: COMMAND_DARKEN or COMMAND_LIGHTEN
  // Drive only pixels whose level changes; a waveform then treats them as starting from white
  bool changed_only;
};

/// Turns one phase of a pass into the 2-bit pixel commands the panel takes, four pixels to a byte with the
/// leftmost pixel in the top bits.
class FrameEncoder {
 public:
  void load(const Pass &pass, uint8_t phase_index) {
    if (pass.phases == nullptr && !pass.changed_only) {
      // 0x55 repeats the command for each of the 4 pixels in a byte
      this->constant_ = pass.command * 0x55u * 0x01010101u;
      return;
    }
    this->constant_ = 0;
    const uint8_t *phase = pass.phases != nullptr ? pass.phases + PHASE_BYTES * phase_index : nullptr;
    for (size_t to = 0; to != 16; to++) {
      for (size_t from = 0; from != 16; from++) {
        uint8_t code;
        if (pass.changed_only && to == from) {
          code = 0;
        } else if (phase == nullptr) {
          code = pass.command;
        } else {
          const size_t source = pass.changed_only ? 15 : from;
          code = (progmem_read_byte(&phase[to * 4 + source / 4]) >> (6 - 2 * (source % 4))) & 0x03;
        }
        for (size_t n = 0; n != 4; n++)
          this->lut_[n][(to << 4) | from] = code << (6 - 2 * n);
      }
    }
  }

  /// The command byte of a single-command pass in all 4 bytes, or 0 when each pixel is looked up
  uint32_t constant() const { return this->constant_; }

  /// Encodes one row: words of 8 pixels from the new image and the old one (nullptr for an all-white old image)
  /// become 2 command bytes each.
  ESPHOME_ALWAYS_INLINE void encode_row(uint8_t *out, const uint32_t *cur, const uint32_t *old, size_t words) const {
    auto *out16 = reinterpret_cast<uint16_t *>(out);
    if (old == nullptr) {
      for (size_t x = 0; x != words; x++) {
        const uint32_t n = cur[x];
        out16[x] = this->encode4_(n, 0xFFFF) | (this->encode4_(n >> 16, 0xFFFF) << 8);
      }
      return;
    }
    for (size_t x = 0; x != words; x++) {
      const uint32_t n = cur[x];
      const uint32_t o = old[x];
      out16[x] = this->encode4_(n, o) | (this->encode4_(n >> 16, o >> 16) << 8);
    }
  }

 protected:
  // The command byte for 4 pixels, from 16 bits of the new and old images
  ESPHOME_ALWAYS_INLINE uint32_t encode4_(uint32_t n, uint32_t o) const {
    return this->lut_[0][((n << 4) & 0xF0) | (o & 0x0F)] | this->lut_[1][(n & 0xF0) | ((o >> 4) & 0x0F)] |
           this->lut_[2][((n >> 4) & 0xF0) | ((o >> 8) & 0x0F)] | this->lut_[3][((n >> 8) & 0xF0) | ((o >> 12) & 0x0F)];
  }

  // Command for each 4-pixel position: lut_[n][(new << 4) | old] already shifted into pixel n's bits
  uint8_t lut_[4][256]{};
  uint32_t constant_{0};
};

}  // namespace esphome::epaper_parallel
