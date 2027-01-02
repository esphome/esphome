#include <gtest/gtest.h>

#include "esphome/components/aec_speexdsp/playback_timing.h"

namespace esphome::aec_speexdsp::testing {

TEST(PlaybackTiming, ReportsCompletionAfterOneRingAndExcludesPadding) {
  PlaybackTiming timing;
  EXPECT_EQ(timing.replace(256, 16000).frames, 0);
  EXPECT_EQ(timing.replace(96, 32000).frames, 0);
  EXPECT_EQ(timing.replace(0, 48000).frames, 0);
  auto first = timing.replace(128, 64000);
  EXPECT_EQ(first.frames, 256);
  EXPECT_EQ(first.end_us, 64000);
  auto partial = timing.replace(0, 80000);
  EXPECT_EQ(partial.frames, 96);
  EXPECT_EQ(partial.end_us, 70000);
  EXPECT_EQ(timing.replace(0, 96000).frames, 0);
  auto wrapped = timing.replace(0, 112000);
  EXPECT_EQ(wrapped.frames, 128);
  EXPECT_EQ(wrapped.end_us, 104000);
}

TEST(PlaybackTiming, ResyncDiscardsStaleCompletions) {
  PlaybackTiming timing;
  timing.replace(256, 16000);
  timing = {};
  for (size_t i = 0; i < DMA_BUFFERS; i++)
    EXPECT_EQ(timing.replace(0, 32000 + i * BLOCK_TIME_US).frames, 0);
}

}  // namespace esphome::aec_speexdsp::testing
