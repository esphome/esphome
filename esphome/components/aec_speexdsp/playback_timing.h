#pragma once

#include "speex_dsp.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace esphome::aec_speexdsp {

static constexpr size_t SAMPLE_RATE = 16000;
static constexpr size_t BLOCK_SIZE = AEC_SPEEX_FRAME_SIZE;
static constexpr size_t DMA_BUFFERS = 3;
static constexpr int64_t BLOCK_TIME_US = BLOCK_SIZE * 1000000 / SAMPLE_RATE;

// One record per TX descriptor, initially filled with silence. A successful full-block
// write reuses the descriptor whose completion we just received.
struct PlaybackTiming {
  struct Completion {
    uint16_t frames;
    int64_t end_us;
  };

  Completion replace(uint16_t written, int64_t sent_us) {
    const uint16_t played = this->frames[this->next];
    this->frames[this->next] = written;
    this->next = (this->next + 1) % DMA_BUFFERS;
    // Real audio precedes any zero padding or beep-only tail.
    const int64_t padding_us = (BLOCK_SIZE - played) * 1000000 / SAMPLE_RATE;
    return {played, sent_us - padding_us};
  }

  std::array<uint16_t, DMA_BUFFERS> frames{};
  size_t next{0};
};

}  // namespace esphome::aec_speexdsp
