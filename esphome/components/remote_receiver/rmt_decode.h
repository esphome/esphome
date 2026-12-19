#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/core/word_access.h"

namespace esphome::remote_receiver {

/// Turn received RMT symbols into signed pulse lengths in µs (mark positive, then times `multiplier`), merging
/// pulses shorter than `filter_ticks` into the one before, and end with the idle pulse when any pulse was written.
/// `Symbol` is rmt_symbol_word_t: each symbol is one 32-bit load, as the ring may be in 32-bit-only IRAM.
/// `out` has room for two pulses per symbol plus two; returns the end of what was written.
template<typename Symbol>
inline int32_t *decode_rmt_symbols(const Symbol *items, size_t count, uint32_t filter_ticks, uint32_t ticks_per_ten_us,
                                   int32_t multiplier, uint32_t idle_us, int32_t *out) {
  int32_t *const begin = out;
  bool prev_level = false;
  bool idle_level = false;
  uint32_t prev_length = 0;
  auto emit = [&](uint32_t ticks, bool level) __attribute__((always_inline)) {
    const int32_t us = static_cast<int32_t>(ticks * 10 / ticks_per_ten_us);
    *out++ = (level ? us : -us) * multiplier;
  };
  auto half = [&](uint32_t duration, bool level) __attribute__((always_inline)) {
    if (level == prev_level || duration < filter_ticks) {
      prev_length += duration;
    } else {
      if (prev_length >= filter_ticks)
        emit(prev_length, prev_level);
      prev_level = level;
      prev_length = duration;
    }
    idle_level = !level;
  };
  for (const Symbol *end = items + count; items != end; items++) {
    Symbol sym;
    sym.val = word_load(items);
    // A zero duration ends the frame; sometimes garbage follows
    if (sym.duration0 == 0u)
      break;
    half(sym.duration0, sym.level0);
    if (sym.duration1 == 0u)
      break;
    half(sym.duration1, sym.level1);
  }
  if (prev_length >= filter_ticks && prev_level != idle_level)
    emit(prev_length, prev_level);
  if (out != begin) {
    const int32_t idle = static_cast<int32_t>(idle_us);
    *out++ = (idle_level ? idle : -idle) * multiplier;
  }
  return out;
}

}  // namespace esphome::remote_receiver
