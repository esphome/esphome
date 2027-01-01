#include <gtest/gtest.h>

#include "dsp_test_backend.h"

#include <array>
#include <cmath>
#include <memory>
#include <random>

namespace esphome::aec_speexdsp::testing {

using Frame = std::array<int16_t, AEC_SPEEX_FRAME_SIZE>;
using State = std::unique_ptr<AecSpeexState, decltype(&aec_speex_destroy)>;

static State create_state(uint16_t length, uint8_t gain = 0, uint32_t free_bytes = 0) {
  aec_speex_test_heap(free_bytes);
  AecSpeexConfig config{length, 15, 40, 15, gain};
  return {aec_speex_create(&config), aec_speex_destroy};
}

TEST(SpeexDSP, RejectsInvalidFilterSizes) {
  for (uint16_t length : {0, 255, 257, 8192, 16384})
    EXPECT_EQ(create_state(length), nullptr);
}

TEST(SpeexDSP, ReservesInternalMemoryAndPlacesLongFiltersInPsram) {
  auto ample = create_state(1024, 0, 300 * 1024);
  ASSERT_NE(ample, nullptr);
  const auto memory = aec_speex_memory(ample.get());
  EXPECT_EQ(memory.external, 0);
  EXPECT_GT(memory.internal, 26 * 1024);

  auto tight = create_state(1024, 0, memory.internal + 96 * 1024 - 1);
  ASSERT_NE(tight, nullptr);
  EXPECT_EQ(aec_speex_memory(tight.get()).external, 26 * 1024);

  auto low = create_state(1024, 0, 96 * 1024);
  ASSERT_NE(low, nullptr);
  EXPECT_EQ(aec_speex_memory(low.get()).internal, 0);

  auto large = create_state(4096, 0, 300 * 1024);
  ASSERT_NE(large, nullptr);
  EXPECT_EQ(aec_speex_memory(large.get()).external, 98 * 1024);
}

TEST(SpeexDSP, PackedRealFftRoundTrip) {
  auto state = create_state(1024);
  ASSERT_NE(state, nullptr);
  std::array<float, 2 * AEC_SPEEX_FRAME_SIZE> data;
  std::mt19937 random(42);
  for (float &sample : data)
    sample = static_cast<float>(random() % 2001) / 1000.f - 1.f;
  auto expected = data;
  aec_speex_test_round_trip(state.get(), data.data());
  for (size_t i = 0; i < data.size(); i++)
    EXPECT_NEAR(data[i], expected[i], 1e-5f) << i;
}

TEST(SpeexDSP, AttenuatesDelayedPlayback) {
  for (uint16_t length : {256, 1024, 4096}) {
    SCOPED_TRACE(length);
    auto state = create_state(length);
    ASSERT_NE(state, nullptr);
    Frame mic{}, playback{}, output{};
    std::array<int16_t, 128> delay{};
    std::mt19937 random(42);
    double before = 0, after = 0;
    for (int block = 0; block < 160; block++) {
      for (size_t i = 0; i < mic.size(); i++) {
        playback[i] = static_cast<int>(random() % 24001) - 12000;
        mic[i] = delay[i % delay.size()] / 2;
        delay[i % delay.size()] = playback[i];
      }
      aec_speex_process(state.get(), mic.data(), playback.data(), output.data());
      if (block >= 128) {
        for (size_t i = 0; i < mic.size(); i++) {
          before += mic[i] * mic[i];
          after += output[i] * output[i];
        }
      }
    }
    EXPECT_GT(before, 0);
    EXPECT_LT(after, before * 0.01);  // At least 20 dB echo reduction after adaptation.
  }
}

TEST(SpeexDSP, PreservesNearEndAudioAndReturnsToSilence) {
  for (uint8_t gain : {0, 12}) {
    auto state = create_state(1024, gain);
    ASSERT_NE(state, nullptr);
    Frame mic{}, playback{}, output{};
    int peak = 0;
    for (int block = 0; block < 96; block++) {
      for (size_t i = 0; i < mic.size(); i++)
        mic[i] =
            block >= 8 && block < 64 ? static_cast<int16_t>(3000.f * std::sin(0.1f * (block * mic.size() + i))) : 0;
      aec_speex_process(state.get(), mic.data(), playback.data(), output.data());
      for (int sample : output) {
        if (block < 8 || block >= 90)
          ASSERT_LE(std::abs(sample), 1);
        if (block >= 12 && block < 64)
          peak = std::max(peak, std::abs(sample));
      }
    }
    EXPECT_GT(peak, 500);
    EXPECT_LT(peak, 32767);
  }
}

}  // namespace esphome::aec_speexdsp::testing
