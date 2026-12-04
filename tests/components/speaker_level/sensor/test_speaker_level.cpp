#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

#include "esphome/components/audio/audio.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/components/speaker_level/speaker_level.h"
#include "esphome/core/application.h"

#include "../common.h"

namespace esphome::speaker_level::testing {

// Collects the warnings logged while it exists
class LogCapture {
 public:
  LogCapture() : previous_(logger::global_logger) {
    this->logger_.pre_setup();
    this->logger_.set_log_level(ESPHOME_LOG_LEVEL_WARN);
    this->logger_.add_log_callback(this, [](void *instance, uint8_t, const char *, const char *message, size_t len) {
      static_cast<LogCapture *>(instance)->messages.emplace_back(message, len);
    });
  }
  ~LogCapture() { logger::global_logger = this->previous_; }

  std::vector<std::string> messages;

 private:
  logger::Logger *previous_;
  logger::Logger logger_{0};
};

class SpeakerLevelTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->level_.set_audio_stream_info(audio::AudioStreamInfo(16, 1, 1000));
    this->level_.set_measurement_duration(20);  // 20 frames at 1 kHz
    this->level_.set_window_storage(this->windows_);
    this->peak_.add_on_state_callback([this](float value) { this->peaks_.push_back(value); });
    this->rms_.add_on_state_callback([this](float value) { this->rms_values_.push_back(value); });
  }

  void loop_at_(uint32_t now_ms) {
    LoopBlockingGuard clock{nullptr, nullptr, now_ms};
    this->level_.loop();
  }

  // Starts through play() and brings both speakers to running
  void start_running_() {
    const auto data = pcm16({0});
    EXPECT_EQ(this->level_.play(data.data(), data.size()), 0u);
    this->loop_at_(0);
    ASSERT_EQ(this->output_.starts, 1);
    this->output_.set_state(speaker::STATE_RUNNING);
    this->loop_at_(16);
    ASSERT_TRUE(this->level_.is_running());
  }

  std::array<LevelWindow, 102> windows_{};
  FakeSpeaker output_;
  SpeakerLevel level_{&output_};
  sensor::Sensor peak_;
  sensor::Sensor rms_;
  std::vector<float> peaks_;
  std::vector<float> rms_values_;
};

TEST_F(SpeakerLevelTest, PublishesEachWindowOnceItHasPlayed) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.set_rms_sensor(&this->rms_);
  this->level_.setup();
  this->level_.dump_config();
  this->start_running_();

  const auto data = repeat(HALF_SCALE_WINDOW, 10);  // two 20-frame windows
  EXPECT_EQ(this->level_.play(data.data(), data.size()), data.size());
  EXPECT_EQ(this->output_.received, data);

  // Written but not yet played: nothing is published
  this->loop_at_(32);
  EXPECT_TRUE(this->peaks_.empty());

  this->output_.report_played(19);
  this->loop_at_(48);
  EXPECT_TRUE(this->peaks_.empty());

  this->output_.report_played(1);
  this->loop_at_(64);
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
  ASSERT_EQ(this->rms_values_.size(), 1u);
  EXPECT_NEAR(this->rms_values_[0], HALF_SCALE_RMS_DB, 0.001f);

  this->output_.report_played(20);
  this->loop_at_(80);
  EXPECT_EQ(this->peaks_.size(), 2u);
}

TEST_F(SpeakerLevelTest, MergesWindowsThatPlayedInTheSameLoopPass) {
  this->level_.set_rms_sensor(&this->rms_);
  this->level_.setup();
  this->start_running_();

  // A loud window then a silent one: their merged RMS is the average of the two mean squares
  std::vector<int16_t> samples(20, 16384);
  samples.resize(40, 0);
  const auto data = pcm16(samples);
  this->level_.play(data.data(), data.size());
  this->output_.report_played(40);
  this->loop_at_(32);

  ASSERT_EQ(this->rms_values_.size(), 1u);
  EXPECT_NEAR(this->rms_values_[0], 10.0f * std::log10(0.125f), 0.001f);

  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(48);
  ASSERT_EQ(this->rms_values_.size(), 2u);
  EXPECT_TRUE(std::isnan(this->rms_values_[1]));
}

TEST_F(SpeakerLevelTest, MeasuresOnlyTheBytesTheOutputAccepted) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running_();

  const auto loud = repeat({16384}, 20);
  this->output_.accept_limit = 0;
  EXPECT_EQ(this->level_.play(loud.data(), loud.size()), 0u);
  this->output_.accept_limit = 10;
  EXPECT_EQ(this->level_.play(loud.data(), loud.size()), 10u);
  this->output_.accept_limit = std::numeric_limits<size_t>::max();
  const auto quiet = repeat({100}, 15);
  this->level_.play(quiet.data(), quiet.size());

  this->output_.report_played(20);
  this->loop_at_(32);
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
}

TEST_F(SpeakerLevelTest, FinishWaitsForRunningThenPublishesSilenceWhenTheOutputStops) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.set_rms_sensor(&this->rms_);
  this->level_.setup();

  this->level_.start();
  this->level_.finish();
  this->loop_at_(0);  // finish waits while starting
  this->loop_at_(16);
  EXPECT_EQ(this->output_.finishes, 0);

  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at_(32);
  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(data.data(), data.size());
  this->loop_at_(48);
  EXPECT_EQ(this->output_.finishes, 1);

  // The output drains, reports the last frames, then stops: the last window goes out, then silence
  this->output_.report_played(20);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(64);
  EXPECT_TRUE(this->level_.is_stopped());
  ASSERT_EQ(this->peaks_.size(), 2u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
  EXPECT_TRUE(std::isnan(this->peaks_[1]));
  ASSERT_EQ(this->rms_values_.size(), 2u);
  EXPECT_TRUE(std::isnan(this->rms_values_[1]));

  // A finish while stopped is dropped
  this->loop_at_(80);
  this->level_.finish();
  this->loop_at_(96);
  EXPECT_EQ(this->output_.finishes, 1);
}

TEST_F(SpeakerLevelTest, StopDropsUnplayedWindows) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running_();

  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(data.data(), data.size());
  this->level_.stop();
  this->level_.start();  // overridden by the stop
  this->loop_at_(32);
  EXPECT_EQ(this->output_.stops, 1);
  EXPECT_EQ(this->level_.play(data.data(), data.size()), 0u);

  this->output_.report_played(20);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(48);
  EXPECT_TRUE(this->level_.is_stopped());
  EXPECT_TRUE(this->peaks_.empty());  // nothing was published, so the sensors are still unknown

  // A second stop while stopped is a no-op
  this->level_.stop();
  this->loop_at_(64);
  EXPECT_EQ(this->output_.stops, 1);
}

TEST_F(SpeakerLevelTest, StartWhileStoppingWaitsForStoppedAndResetsTheStream) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running_();

  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(data.data(), data.size());
  this->level_.stop();
  this->loop_at_(32);
  this->level_.start();
  this->loop_at_(48);
  EXPECT_EQ(this->output_.starts, 1);

  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(64);
  this->loop_at_(80);
  EXPECT_EQ(this->output_.starts, 2);

  // The new stream counts frames from zero
  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at_(96);
  this->level_.play(data.data(), data.size());
  this->output_.report_played(20);
  this->loop_at_(112);
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
}

TEST_F(SpeakerLevelTest, AudioFromAPlayThatOutlivedAStopIsNotMeasured) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running_();

  // While the output blocks, the speaker is stopped and started again
  this->output_.on_play = [this]() {
    this->level_.stop();
    this->loop_at_(32);
    this->output_.set_state(speaker::STATE_STOPPED);
    this->loop_at_(48);
    this->level_.start();
    this->loop_at_(64);
  };
  const auto loud = repeat(HALF_SCALE_WINDOW, 5);
  EXPECT_EQ(this->level_.play(loud.data(), loud.size()), loud.size());
  this->output_.on_play = nullptr;

  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at_(80);
  const auto quiet = repeat({100}, 20);
  this->level_.play(quiet.data(), quiet.size());
  this->output_.report_played(20);
  this->loop_at_(96);
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_NEAR(this->peaks_[0], 20.0f * std::log10(100.0f / 32768.0f), 0.001f);
}

TEST_F(SpeakerLevelTest, AFormatChangeRestartsTheOutputWithTheNewFormat) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running_();

  const auto mono = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(mono.data(), mono.size());
  this->output_.report_played(20);
  this->loop_at_(32);
  ASSERT_EQ(this->peaks_.size(), 1u);
  this->output_.received.clear();

  // Audio in the new format is refused, and stops the output speaker so it can start again in that format
  this->level_.set_audio_stream_info(audio::AudioStreamInfo(16, 2, 1000));
  const auto stereo = repeat(HALF_SCALE_WINDOW, 10);  // 20 stereo frames
  EXPECT_EQ(this->level_.play(stereo.data(), stereo.size()), 0u);
  this->loop_at_(48);
  EXPECT_EQ(this->output_.stops, 1);
  EXPECT_EQ(this->level_.play(stereo.data(), stereo.size()), 0u);
  EXPECT_TRUE(this->output_.received.empty());

  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(64);
  EXPECT_TRUE(this->level_.is_stopped());
  ASSERT_EQ(this->peaks_.size(), 2u);
  EXPECT_TRUE(std::isnan(this->peaks_[1]));

  // The next play() starts it again
  EXPECT_EQ(this->level_.play(stereo.data(), stereo.size()), 0u);
  this->loop_at_(80);
  EXPECT_EQ(this->output_.starts, 2);
  EXPECT_EQ(this->output_.get_audio_stream_info(), audio::AudioStreamInfo(16, 2, 1000));

  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at_(96);
  EXPECT_EQ(this->level_.play(stereo.data(), stereo.size()), stereo.size());
  this->output_.report_played(19);
  this->loop_at_(112);
  EXPECT_EQ(this->peaks_.size(), 2u);  // the window is 20 stereo frames
  this->output_.report_played(1);
  this->loop_at_(128);
  ASSERT_EQ(this->peaks_.size(), 3u);
  EXPECT_NEAR(this->peaks_[2], HALF_SCALE_PEAK_DB, 0.001f);
}

TEST_F(SpeakerLevelTest, DrainIsPassedOnAndIdleFollowsTheOutput) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();

  // A drain sent right after a start waits for the start
  this->level_.start();
  this->level_.drain();
  this->loop_at_(0);
  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at_(16);
  EXPECT_EQ(this->output_.drains, 0);
  this->loop_at_(32);
  EXPECT_EQ(this->output_.drains, 1);

  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(data.data(), data.size());
  this->output_.buffered = true;
  EXPECT_FALSE(this->level_.is_played_out());

  // The output plays out and goes idle: the last window goes out, then NAN once
  this->output_.report_played(20);
  this->output_.buffered = false;
  this->output_.set_state(speaker::STATE_IDLE);
  this->loop_at_(48);
  EXPECT_TRUE(this->level_.is_running());
  EXPECT_TRUE(this->level_.is_played_out());
  ASSERT_EQ(this->peaks_.size(), 2u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
  EXPECT_TRUE(std::isnan(this->peaks_[1]));
  this->loop_at_(64);
  EXPECT_EQ(this->peaks_.size(), 2u);

  // Idle still takes audio, finish and drain
  EXPECT_EQ(this->level_.play(data.data(), data.size()), data.size());
  this->level_.finish();
  this->level_.drain();
  this->loop_at_(80);
  EXPECT_EQ(this->output_.finishes, 1);
  EXPECT_EQ(this->output_.drains, 2);

  // Playing again makes it unplayed straight away, and running on the next pass
  this->output_.set_state(speaker::STATE_RUNNING);
  EXPECT_FALSE(this->level_.is_played_out());
  this->loop_at_(96);
  EXPECT_FALSE(this->level_.is_played_out());

  // A drain while stopped is dropped
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(112);
  this->level_.drain();
  this->loop_at_(128);
  EXPECT_EQ(this->output_.drains, 2);
}

TEST_F(SpeakerLevelTest, PausePublishesNanOnceAndHoldsWindowsUntilTheResume) {
  this->level_.set_rms_sensor(&this->rms_);
  this->level_.setup();
  this->start_running_();

  const auto data = repeat(HALF_SCALE_WINDOW, 10);  // two windows
  this->level_.play(data.data(), data.size());
  this->output_.report_played(20);
  this->loop_at_(32);
  ASSERT_EQ(this->rms_values_.size(), 1u);

  // Frames still in the output when it paused are reported, but the window waits for the resume
  this->level_.set_pause_state(true);
  this->output_.report_played(20);
  this->loop_at_(48);
  this->loop_at_(64);
  ASSERT_EQ(this->rms_values_.size(), 2u);
  EXPECT_TRUE(std::isnan(this->rms_values_[1]));

  this->level_.set_pause_state(false);
  this->loop_at_(80);
  ASSERT_EQ(this->rms_values_.size(), 3u);
  EXPECT_NEAR(this->rms_values_[2], HALF_SCALE_RMS_DB, 0.001f);
}

TEST_F(SpeakerLevelTest, StartWhileRunningIsANoOp) {
  this->level_.setup();
  this->start_running_();
  this->level_.start();
  this->loop_at_(32);
  EXPECT_EQ(this->output_.starts, 1);
  EXPECT_TRUE(this->level_.is_running());
}

TEST_F(SpeakerLevelTest, RepeatedStartsAndStopsWaitForTheTransition) {
  this->level_.setup();
  this->level_.start();
  this->loop_at_(0);
  this->level_.start();  // already starting
  this->loop_at_(16);
  EXPECT_EQ(this->output_.starts, 1);

  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at_(32);
  this->level_.stop();
  this->loop_at_(48);
  this->level_.stop();  // already stopping
  this->loop_at_(64);
  EXPECT_EQ(this->output_.stops, 1);
  EXPECT_FALSE(this->level_.is_stopped());
}

TEST_F(SpeakerLevelTest, StopWhileStartingStopsTheOutput) {
  this->level_.setup();
  this->level_.start();
  this->loop_at_(0);
  this->level_.stop();
  this->loop_at_(16);
  EXPECT_EQ(this->output_.stops, 1);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(32);
  EXPECT_TRUE(this->level_.is_stopped());
}

TEST_F(SpeakerLevelTest, GivesUpWhenTheOutputNeverStartsOrStops) {
  this->level_.setup();
  this->level_.start();
  this->loop_at_(0);
  this->loop_at_(5000);
  EXPECT_EQ(this->output_.stops, 0);
  this->loop_at_(5001);
  EXPECT_EQ(this->output_.stops, 1);

  this->output_.set_state(speaker::STATE_STARTING);  // stuck, never reaching stopped
  this->loop_at_(10001);
  EXPECT_FALSE(this->level_.is_stopped());
  this->loop_at_(10002);
  EXPECT_TRUE(this->level_.is_stopped());
}

TEST_F(SpeakerLevelTest, LeavesStreamsItCantReadUnmeasured) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.set_audio_stream_info(audio::AudioStreamInfo(8, 1, 1000));
  this->level_.setup();
  this->start_running_();

  const std::vector<uint8_t> data(40, 0x7F);
  EXPECT_EQ(this->level_.play(data.data(), data.size()), data.size());
  this->output_.report_played(40);
  this->loop_at_(32);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(48);
  EXPECT_TRUE(this->level_.is_stopped());
  EXPECT_TRUE(this->peaks_.empty());
}

TEST_F(SpeakerLevelTest, WithoutSensorsItOnlyPassesAudioThrough) {
  this->level_.setup();
  this->start_running_();
  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  EXPECT_EQ(this->level_.play(data.data(), data.size()), data.size());
  this->output_.report_played(20);
  this->loop_at_(32);
  EXPECT_EQ(this->output_.received, data);
}

TEST_F(SpeakerLevelTest, WarnsWhenWindowsAreDropped) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.set_window_storage(std::span<LevelWindow>(this->windows_.data(), 4));
  this->level_.setup();
  this->start_running_();

  const auto data = repeat({1000}, 100);  // 5 windows
  this->level_.play(data.data(), data.size());
  LogCapture log;
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at_(32);
  EXPECT_TRUE(this->level_.is_stopped());
  ASSERT_EQ(log.messages.size(), 1u);
  EXPECT_NE(log.messages[0].find("Dropped 1 windows"), std::string::npos);
}

TEST_F(SpeakerLevelTest, ForwardsControlsAndPlaybackReports) {
  this->level_.setup();

  std::vector<uint32_t> reported;
  this->level_.add_audio_output_callback(
      [&reported](uint32_t frames, int64_t timestamp) { reported.push_back(frames + timestamp); });
  this->output_.report_played(7, 100);
  ASSERT_EQ(reported.size(), 1u);
  EXPECT_EQ(reported[0], 107u);

  this->level_.set_pause_state(true);
  EXPECT_TRUE(this->output_.paused);
  EXPECT_TRUE(this->level_.get_pause_state());

  this->output_.buffered = true;
  EXPECT_TRUE(this->level_.has_buffered_data());

  this->level_.set_mute_state(true);
  EXPECT_TRUE(this->output_.get_mute_state());
  EXPECT_TRUE(this->level_.get_mute_state());

  this->level_.set_volume(0.25f);
  EXPECT_FLOAT_EQ(this->output_.get_volume(), 0.25f);
  EXPECT_FLOAT_EQ(this->level_.get_volume(), 0.25f);
}

TEST_F(SpeakerLevelTest, CopiesTheStreamInfoToTheOutputOnStart) {
  this->level_.set_audio_stream_info(audio::AudioStreamInfo(24, 2, 48000));
  this->level_.setup();
  this->level_.start();
  this->loop_at_(0);
  EXPECT_EQ(this->output_.get_audio_stream_info(), audio::AudioStreamInfo(24, 2, 48000));
}

}  // namespace esphome::speaker_level::testing
