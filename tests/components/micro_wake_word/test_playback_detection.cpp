#ifdef USE_HOST
#include <gtest/gtest.h>

#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#define USE_ESP32
#include "esphome/components/micro_wake_word/playback_detection.h"

namespace esphome::micro_wake_word::testing {
using Result = PlaybackDetection::Result;

TEST(PlaybackDetectionTest, DelayedReferenceCatchesUpToTheFirstPositiveScore) {
  for (uint32_t start : {1000U, UINT32_MAX - 15}) {
    PlaybackDetection detection;
    // The reference trails the microphone by 40 ms.
    auto current = [&detection](uint32_t now) {
      return static_cast<int32_t>(now - 40 - detection.target_ms(now)) >= 0;
    };
    DetectionEvent event{};
    event.detected = true;
    event.average_probability = 200;
    EXPECT_EQ(detection.target_ms(start), start);
    EXPECT_EQ(detection.process(event, start, false, current(start)), Result::RESULT_SKIP);
    event = {};
    EXPECT_EQ(detection.target_ms(start + 30), start);
    EXPECT_EQ(detection.process(event, start + 30, false, current(start + 30)), Result::RESULT_SKIP);
    event = {};
    EXPECT_EQ(detection.target_ms(start + 60), start);
    EXPECT_EQ(detection.process(event, start + 60, false, current(start + 60)), Result::RESULT_ACCEPT);
    EXPECT_TRUE(event.detected);
    EXPECT_EQ(event.average_probability, 200);
    EXPECT_EQ(detection.target_ms(start + 90), start + 90);
  }
}

TEST(PlaybackDetectionTest, HeldDetectionKeepsItsAgeWhileTheReferenceIsLate) {
  for (uint32_t start : {1010U, 5U}) {
    PlaybackDetection detection;
    DetectionEvent event{};
    event.detected = true;
    EXPECT_EQ(detection.age_ms(start, start - 10), 10);
    ASSERT_EQ(detection.process(event, start, false, false), Result::RESULT_SKIP);
    EXPECT_EQ(detection.age_ms(start + 60, start - 10), 10);
    EXPECT_EQ(detection.age_ms(start + 60, start + 50), -50);
    event.detected = false;
    ASSERT_EQ(detection.process(event, start + 60, true, true), Result::RESULT_REJECT);
    EXPECT_EQ(detection.age_ms(start + 90, start - 10), 100);
  }
}

TEST(PlaybackDetectionTest, VadCanPassOnALaterPositiveScore) {
  PlaybackDetection detection;
  DetectionEvent event{};
  event.detected = true;
  event.blocked_by_vad = true;
  ASSERT_EQ(detection.process(event, 1000, false, false), Result::RESULT_SKIP);
  event.blocked_by_vad = false;
  ASSERT_EQ(detection.process(event, 1030, false, false), Result::RESULT_SKIP);
  EXPECT_EQ(detection.target_ms(1060), 1000);
  event.detected = false;
  event.blocked_by_vad = true;
  ASSERT_EQ(detection.process(event, 1060, false, true), Result::RESULT_ACCEPT);
  EXPECT_TRUE(event.detected);
  EXPECT_FALSE(event.blocked_by_vad);
}

TEST(PlaybackDetectionTest, StalledReferenceReturnsOriginalVadDecisionOnce) {
  for (bool blocked : {false, true}) {
    PlaybackDetection detection;
    DetectionEvent event{};
    event.detected = true;
    event.blocked_by_vad = blocked;
    ASSERT_EQ(detection.process(event, 1000, false, false), Result::RESULT_SKIP);
    event.detected = false;
    event.blocked_by_vad = !blocked;
    EXPECT_EQ(detection.process(event, 1099, false, false), Result::RESULT_SKIP);
    EXPECT_EQ(detection.process(event, 1100, false, false), Result::RESULT_TIMEOUT);
    EXPECT_TRUE(event.detected);
    EXPECT_EQ(event.blocked_by_vad, blocked);
    event.detected = false;
    EXPECT_EQ(detection.process(event, 1130, false, true), Result::RESULT_SKIP);
  }
}

TEST(PlaybackDetectionTest, DelayedEchoVetoEndsWhenTheScoreHasFallen) {
  PlaybackDetection detection;
  DetectionEvent event{};
  event.detected = true;
  ASSERT_EQ(detection.process(event, 1000, false, false), Result::RESULT_SKIP);
  event.detected = false;
  EXPECT_EQ(detection.process(event, 1030, true, true), Result::RESULT_REJECT);
  event.detected = true;
  EXPECT_EQ(detection.process(event, 1120, false, true), Result::RESULT_ACCEPT);
}

TEST(PlaybackDetectionTest, DelayedEchoVetoLastsUntilTheScoreFalls) {
  PlaybackDetection detection;
  DetectionEvent event{};
  event.detected = true;
  ASSERT_EQ(detection.process(event, 1000, false, false), Result::RESULT_SKIP);
  EXPECT_EQ(detection.process(event, 1030, true, true), Result::RESULT_REJECT);
  EXPECT_EQ(detection.process(event, 1060, false, true), Result::RESULT_SKIP);
  event.detected = false;
  EXPECT_EQ(detection.process(event, 1090, false, true), Result::RESULT_SKIP);
  event.detected = true;
  EXPECT_EQ(detection.process(event, 1120, false, true), Result::RESULT_ACCEPT);
}
}  // namespace esphome::micro_wake_word::testing
#endif
