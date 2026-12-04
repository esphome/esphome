#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>

#include "esphome/components/speaker_level/speaker_level.h"
#include "../common.h"

namespace esphome::speaker_level::testing {

TEST(LevelMeter, MeasuresAWindowOfSixteenBitMono) {
  LevelMeter meter;
  meter.init(4);
  meter.reset(2, 1, 4);
  const auto data = pcm16(HALF_SCALE_WINDOW);
  meter.add(data.data(), data.size());

  LevelWindow window{};
  ASSERT_EQ(meter.pop_played(4, window), 1u);
  EXPECT_EQ(window.end_frame, 4u);
  EXPECT_EQ(window.peak_squared, 1u << 28);
  EXPECT_EQ(window.sum_squared, 1u << 29);
  EXPECT_EQ(meter.get_samples_per_window(), 4u);
}

TEST(LevelMeter, FullScaleNegativeSampleDoesNotOverflow) {
  LevelMeter meter;
  meter.init(1);
  meter.reset(2, 1, 1);
  const auto data = pcm16({-32768});
  meter.add(data.data(), data.size());

  LevelWindow window{};
  ASSERT_EQ(meter.pop_played(1, window), 1u);
  EXPECT_EQ(window.peak_squared, 1u << 30);
  EXPECT_EQ(window.sum_squared, 1ull << 30);
}

TEST(LevelMeter, JoinsSamplesSplitAcrossCalls) {
  for (size_t bytes_per_sample : {2u, 3u, 4u}) {
    LevelMeter meter;
    meter.init(2);
    meter.reset(bytes_per_sample, 1, 4);
    const auto data = pcm_wide(HALF_SCALE_WINDOW, bytes_per_sample);
    // One byte at a time splits every sample; the first byte alone is never a whole sample
    for (uint8_t byte : data)
      meter.add(&byte, 1);

    LevelWindow window{};
    ASSERT_EQ(meter.pop_played(4, window), 1u) << bytes_per_sample;
    EXPECT_EQ(window.peak_squared, 1u << 28) << bytes_per_sample;
    EXPECT_EQ(window.sum_squared, 1u << 29) << bytes_per_sample;
  }
}

TEST(LevelMeter, CarriesALeftoverByteIntoTheNextCall) {
  LevelMeter meter;
  meter.init(2);
  meter.reset(2, 1, 4);
  const auto data = pcm16(HALF_SCALE_WINDOW);
  meter.add(data.data(), 3);
  meter.add(data.data() + 3, data.size() - 3);

  LevelWindow window{};
  ASSERT_EQ(meter.pop_played(4, window), 1u);
  EXPECT_EQ(window.sum_squared, 1u << 29);
}

TEST(LevelMeter, CountsStereoWindowsInFrames) {
  LevelMeter meter;
  meter.init(4);
  meter.reset(2, 2, 2);
  const auto data = pcm16(HALF_SCALE_WINDOW);  // two stereo frames
  meter.add(data.data(), data.size());

  LevelWindow window{};
  EXPECT_EQ(meter.get_samples_per_window(), 4u);
  EXPECT_EQ(meter.pop_played(1, window), 0u);
  ASSERT_EQ(meter.pop_played(2, window), 1u);
  EXPECT_EQ(window.end_frame, 2u);
}

TEST(LevelMeter, HoldsWindowsUntilTheyArePlayedAndMergesTheDueOnes) {
  LevelMeter meter;
  meter.init(4);
  meter.reset(2, 1, 2);
  const auto data = pcm16({100, 0, 300, 0, 200, 0});
  meter.add(data.data(), data.size());

  LevelWindow window{};
  EXPECT_EQ(meter.pop_played(1, window), 0u);
  ASSERT_EQ(meter.pop_played(5, window), 2u);
  EXPECT_EQ(window.end_frame, 4u);
  EXPECT_EQ(window.peak_squared, 300u * 300u);
  EXPECT_EQ(window.sum_squared, 100u * 100u + 300u * 300u);

  ASSERT_EQ(meter.pop_played(6, window), 1u);
  EXPECT_EQ(window.peak_squared, 200u * 200u);
  EXPECT_EQ(meter.pop_played(100, window), 0u);
}

TEST(LevelMeter, PlayedCountFarBehindIsNotDue) {
  LevelMeter meter;
  meter.init(1);
  meter.reset(2, 1, 1);
  const auto data = pcm16({1000});
  meter.add(data.data(), data.size());

  // Unsigned, 0xFFFFFFF0 is past frame 1; as a wrapped position it is 17 frames before it
  LevelWindow window{};
  EXPECT_EQ(meter.pop_played(0xFFFFFFF0u, window), 0u);
  EXPECT_EQ(meter.pop_played(1, window), 1u);
}

TEST(LevelMeter, DropsWindowsWhenTheQueueIsFull) {
  LevelMeter meter;
  meter.init(2);
  meter.reset(2, 1, 1);
  const auto data = pcm16({1, 2, 3});
  meter.add(data.data(), data.size());
  EXPECT_EQ(meter.get_dropped_windows(), 1u);

  LevelWindow window{};
  ASSERT_EQ(meter.pop_played(1, window), 1u);
  const auto more = pcm16({4});
  meter.add(more.data(), more.size());
  EXPECT_EQ(meter.get_dropped_windows(), 1u);
  ASSERT_EQ(meter.pop_played(10, window), 2u);
  EXPECT_EQ(window.peak_squared, 16u);
}

TEST(LevelMeter, ClearDropsQueuedWindowsAndResetStartsAgain) {
  LevelMeter meter;
  meter.init(4);
  meter.reset(2, 1, 1);
  const auto data = pcm16({1, 2});
  meter.add(data.data(), data.size());
  meter.clear();

  LevelWindow window{};
  EXPECT_EQ(meter.pop_played(10, window), 0u);

  meter.reset(2, 1, 1);
  meter.add(data.data(), 1);  // half a sample left over from a stopped stream
  meter.reset(2, 1, 1);
  meter.add(data.data(), data.size());
  ASSERT_EQ(meter.pop_played(1, window), 1u);
  EXPECT_EQ(window.peak_squared, 1u);
}

}  // namespace esphome::speaker_level::testing
