#ifdef USE_HOST
#include <gtest/gtest.h>

#include <array>

#include "esphome/components/host/preferences.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#define USE_ESP32
#define USE_MICRO_WAKE_WORD_PLAYBACK
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the ESP-only code with the host inference double.
#include "esphome/components/micro_wake_word/playback_detection.cpp"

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

// Two wake words with their references. As in the inference task, all microphone models hear the same features and
// all references hear the same playback.
class PlaybackTargetTest : public ::testing::Test {
 protected:
  using Results = std::array<Result, 2>;
  static constexpr int8_t SILENCE = 0, STOP = 1, NABU = 2;
  static constexpr uint8_t STOP_DATA[]{STOP}, NABU_DATA[]{NABU};
  static constexpr uint32_t WINDOW_MS = 250;
  static constexpr Result SKIP = Result::RESULT_SKIP, REJECT = Result::RESULT_REJECT, ACCEPT = Result::RESULT_ACCEPT,
                          TIMEOUT = Result::RESULT_TIMEOUT;

  void SetUp() override {
    // Leave the cooldown that follows the load of a microphone model.
    for (unsigned i = 0; i < MIN_SLICES_BEFORE_DETECTION + 3u; ++i)
      this->hear(SILENCE, 0);
    this->update();
  }
  void TearDown() override { failing_word = 0; }
  // Returns whether each reference started.
  std::array<bool, 2> update() { return {this->targets_[0].update(), this->targets_[1].update()}; }
  void restart_stream() {
    for (auto &target : this->targets_)
      target.restart_stream();
  }
  // Each score needs three slices.
  void play(int8_t value, uint32_t time_ms) {
    std::array<int8_t, PREPROCESSOR_FEATURE_SIZE> features;
    features.fill(value);
    for (unsigned slice = 0; slice < 3; ++slice) {
      for (auto &target : this->targets_)
        target.process_playback(features.data(), time_ms);
    }
    this->checked_ms_ = time_ms;
  }
  Results hear(int8_t value, uint32_t now_ms) {
    std::array<int8_t, PREPROCESSOR_FEATURE_SIZE> features;
    features.fill(value);
    Results results;
    for (size_t i = 0; i < results.size(); ++i) {
      for (unsigned slice = 0; slice < 3; ++slice)
        EXPECT_TRUE(this->models_[i].perform_streaming_inference(features.data()));
      DetectionEvent event = this->models_[i].determine_detected();
      results[i] = this->targets_[i].process(event, now_ms, this->checked_ms_, WINDOW_MS);
    }
    return results;
  }

  bool preferences_{(host::setup_preferences(), true)};
  WakeWordModel models_[2]{{"stop", STOP_DATA, 1, 127, 1, "Stop", 1024, true, true},
                           {"nabu", NABU_DATA, 1, 127, 1, "Okay Nabu", 1024, true, true}};
  WakeWordModel references_[2]{{"stop_playback", STOP_DATA, 1, 127, 1, "Stop", 1024, true, true},
                               {"nabu_playback", NABU_DATA, 1, 127, 1, "Okay Nabu", 1024, true, true}};
  PlaybackTarget targets_[2]{{&this->models_[0], &this->references_[0]}, {&this->models_[1], &this->references_[1]}};
  uint32_t checked_ms_{};
};

TEST_F(PlaybackTargetTest, AMatchRejectsOnlyItsOwnWord) {
  this->play(STOP, 1000);
  this->play(SILENCE, 1030);
  EXPECT_EQ(this->hear(STOP, 1030), (Results{REJECT, SKIP}));
  // A person says the other word while the match is still valid.
  this->play(SILENCE, 1060);
  EXPECT_EQ(this->hear(NABU, 1060), (Results{SKIP, ACCEPT}));

  this->play(NABU, 2000);
  this->play(SILENCE, 2030);
  EXPECT_EQ(this->hear(NABU, 2030), (Results{SKIP, REJECT}));
  this->play(SILENCE, 2060);
  EXPECT_EQ(this->hear(STOP, 2060), (Results{ACCEPT, SKIP}));
}

TEST_F(PlaybackTargetTest, AMatchEndsAfterTheWindow) {
  this->play(NABU, 1000);
  this->play(SILENCE, 1000 + WINDOW_MS);
  EXPECT_EQ(this->hear(NABU, 1000 + WINDOW_MS), (Results{SKIP, REJECT}));
  this->play(NABU, 2000);
  this->play(SILENCE, 2001 + WINDOW_MS);
  EXPECT_EQ(this->hear(SILENCE, 2000 + WINDOW_MS), (Results{SKIP, SKIP}));
  EXPECT_EQ(this->hear(NABU, 2001 + WINDOW_MS), (Results{SKIP, ACCEPT}));
}

TEST_F(PlaybackTargetTest, EachWordHoldsItsOwnDetection) {
  this->play(SILENCE, 990);
  EXPECT_EQ(this->hear(STOP, 1000), (Results{SKIP, SKIP}));
  EXPECT_EQ(this->hear(NABU, 1030), (Results{SKIP, SKIP}));
  // The late playback has only the second word.
  this->play(SILENCE, 1000);
  EXPECT_EQ(this->hear(SILENCE, 1060), (Results{ACCEPT, SKIP}));
  this->play(NABU, 1030);
  EXPECT_EQ(this->hear(SILENCE, 1090), (Results{SKIP, REJECT}));
}

TEST_F(PlaybackTargetTest, AMatchSurvivesAGapInThePlayback) {
  this->play(NABU, 1000);
  this->restart_stream();
  this->play(SILENCE, 1030);
  EXPECT_EQ(this->hear(NABU, 1030), (Results{SKIP, REJECT}));
  this->play(SILENCE, 1060);
  EXPECT_EQ(this->hear(STOP, 1060), (Results{ACCEPT, SKIP}));
}

TEST_F(PlaybackTargetTest, AFailedReferenceAcceptsAtOnceUntilTheStreamRestarts) {
  failing_word = NABU;
  this->play(NABU, 1000);
  this->play(STOP, 1000);
  failing_word = 0;
  // The failed reference does not hold its word, and the other reference still works.
  EXPECT_EQ(this->hear(NABU, 1030), (Results{SKIP, ACCEPT}));
  this->play(SILENCE, 1060);
  EXPECT_EQ(this->hear(STOP, 1060), (Results{REJECT, SKIP}));

  this->play(NABU, 2000);
  EXPECT_EQ(this->hear(NABU, 2000), (Results{SKIP, ACCEPT}));
  this->restart_stream();
  this->play(NABU, 3000);
  EXPECT_EQ(this->hear(NABU, 3000), (Results{SKIP, REJECT}));
}

TEST_F(PlaybackTargetTest, ADisabledWordStopsOnlyItsOwnReference) {
  this->play(NABU, 990);
  this->play(STOP, 990);
  this->models_[1].disable();
  EXPECT_EQ(this->update(), (std::array<bool, 2>{false, false}));
  EXPECT_TRUE(this->targets_[0].is_running());
  EXPECT_FALSE(this->targets_[1].is_running());
  this->models_[1].enable();
  EXPECT_EQ(this->update(), (std::array<bool, 2>{false, true}));
  EXPECT_TRUE(this->targets_[1].is_running());
  EXPECT_EQ(this->update(), (std::array<bool, 2>{false, false}));
  this->play(SILENCE, 1000);
  EXPECT_EQ(this->hear(STOP, 1000), (Results{REJECT, SKIP}));
  // The match of the disabled word is gone. Its model is in the cooldown after the load, so use an event.
  DetectionEvent event{};
  event.detected = true;
  EXPECT_EQ(this->targets_[1].process(event, 1000, this->checked_ms_, WINDOW_MS), ACCEPT);
}

TEST_F(PlaybackTargetTest, ADisabledWordForgetsAHeldDetection) {
  this->play(SILENCE, 990);
  EXPECT_EQ(this->hear(NABU, 1000), (Results{SKIP, SKIP}));
  this->models_[1].disable();
  this->update();
  this->models_[1].enable();
  this->update();
  this->play(SILENCE, 1030);
  EXPECT_EQ(this->hear(SILENCE, 1030), (Results{SKIP, SKIP}));
}

TEST_F(PlaybackTargetTest, AReferenceFollowsTheCutoffOfItsWord) {
  this->models_[1].set_probability_cutoff(102);
  this->update();
  EXPECT_EQ(this->references_[0].get_probability_cutoff(), 127);
  EXPECT_EQ(this->references_[1].get_probability_cutoff(), 102);
}
}  // namespace esphome::micro_wake_word::testing
#endif
