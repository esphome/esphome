#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <vector>

#include "esphome/components/audio/audio.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/components/speaker_level/speaker_level.h"
#include "esphome/core/application.h"

#include "../common.h"

namespace esphome::speaker_level::testing {

class SpeakerLevelTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->level_.set_audio_stream_info(audio::AudioStreamInfo(16, 1, 1000));
    this->level_.set_measurement_duration(20);  // 20 frames at 1 kHz
    this->peak_.add_on_state_callback([this](float value) { this->peaks_.push_back(value); });
    this->rms_.add_on_state_callback([this](float value) { this->rms_values_.push_back(value); });
  }

  void loop_at(uint32_t now_ms) {
    LoopBlockingGuard clock{nullptr, nullptr, now_ms};
    this->level_.loop();
  }

  // Starts through play() and brings both speakers to running
  void start_running() {
    const auto data = pcm16({0});
    EXPECT_EQ(this->level_.play(data.data(), data.size()), 0u);
    this->loop_at(0);
    ASSERT_EQ(this->output_.starts, 1);
    this->output_.set_state(speaker::STATE_RUNNING);
    this->loop_at(16);
    ASSERT_TRUE(this->level_.is_running());
  }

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
  this->start_running();

  const auto data = repeat(HALF_SCALE_WINDOW, 10);  // two 20-frame windows
  EXPECT_EQ(this->level_.play(data.data(), data.size()), data.size());
  EXPECT_EQ(this->output_.received, data);

  // Written but not yet played: nothing is published
  this->loop_at(32);
  EXPECT_TRUE(this->peaks_.empty());

  this->output_.report_played(19);
  this->loop_at(48);
  EXPECT_TRUE(this->peaks_.empty());

  this->output_.report_played(1);
  this->loop_at(64);
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
  ASSERT_EQ(this->rms_values_.size(), 1u);
  EXPECT_NEAR(this->rms_values_[0], HALF_SCALE_RMS_DB, 0.001f);

  this->output_.report_played(20);
  this->loop_at(80);
  EXPECT_EQ(this->peaks_.size(), 2u);
}

TEST_F(SpeakerLevelTest, MergesWindowsThatPlayedInTheSameLoopPass) {
  this->level_.set_rms_sensor(&this->rms_);
  this->level_.setup();
  this->start_running();

  // A loud window then a silent one: their merged RMS is the average of the two mean squares
  std::vector<int16_t> samples(20, 16384);
  samples.resize(40, 0);
  const auto data = pcm16(samples);
  this->level_.play(data.data(), data.size());
  this->output_.report_played(40);
  this->loop_at(32);

  ASSERT_EQ(this->rms_values_.size(), 1u);
  EXPECT_NEAR(this->rms_values_[0], 10.0f * std::log10(0.125f), 0.001f);

  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(48);
  ASSERT_EQ(this->rms_values_.size(), 2u);
  EXPECT_TRUE(std::isnan(this->rms_values_[1]));
}

TEST_F(SpeakerLevelTest, MeasuresOnlyTheBytesTheOutputAccepted) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running();

  const auto loud = repeat({16384}, 20);
  this->output_.accept_limit = 0;
  EXPECT_EQ(this->level_.play(loud.data(), loud.size()), 0u);
  this->output_.accept_limit = 10;
  EXPECT_EQ(this->level_.play(loud.data(), loud.size()), 10u);
  this->output_.accept_limit = std::numeric_limits<size_t>::max();
  const auto quiet = repeat({100}, 15);
  this->level_.play(quiet.data(), quiet.size());

  this->output_.report_played(20);
  this->loop_at(32);
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
}

TEST_F(SpeakerLevelTest, FinishWaitsForRunningThenPublishesSilenceWhenTheOutputStops) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.set_rms_sensor(&this->rms_);
  this->level_.setup();

  this->level_.start();
  this->level_.finish();
  this->loop_at(0);  // finish waits while starting
  this->loop_at(16);
  EXPECT_EQ(this->output_.finishes, 0);

  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at(32);
  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(data.data(), data.size());
  this->loop_at(48);
  EXPECT_EQ(this->output_.finishes, 1);

  // The output drains, reports the last frames, then stops: the last window goes out, then silence
  this->output_.report_played(20);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(64);
  EXPECT_TRUE(this->level_.is_stopped());
  ASSERT_EQ(this->peaks_.size(), 2u);
  EXPECT_NEAR(this->peaks_[0], HALF_SCALE_PEAK_DB, 0.001f);
  EXPECT_TRUE(std::isnan(this->peaks_[1]));
  ASSERT_EQ(this->rms_values_.size(), 2u);
  EXPECT_TRUE(std::isnan(this->rms_values_[1]));

  // A finish while stopped is dropped
  this->loop_at(80);
  this->level_.finish();
  this->loop_at(96);
  EXPECT_EQ(this->output_.finishes, 1);
}

TEST_F(SpeakerLevelTest, StopDropsUnplayedWindows) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running();

  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(data.data(), data.size());
  this->level_.stop();
  this->level_.start();  // overridden by the stop
  this->loop_at(32);
  EXPECT_EQ(this->output_.stops, 1);
  EXPECT_EQ(this->level_.play(data.data(), data.size()), 0u);

  this->output_.report_played(20);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(48);
  EXPECT_TRUE(this->level_.is_stopped());
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_TRUE(std::isnan(this->peaks_[0]));

  // A second stop while stopped is a no-op
  this->level_.stop();
  this->loop_at(64);
  EXPECT_EQ(this->output_.stops, 1);
}

TEST_F(SpeakerLevelTest, StartWhileStoppingWaitsForStoppedAndResetsTheStream) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running();

  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(data.data(), data.size());
  this->level_.stop();
  this->loop_at(32);
  this->level_.start();
  this->loop_at(48);
  EXPECT_EQ(this->output_.starts, 1);

  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(64);
  this->loop_at(80);
  EXPECT_EQ(this->output_.starts, 2);

  // The new stream counts frames from zero
  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at(96);
  this->level_.play(data.data(), data.size());
  this->output_.report_played(20);
  this->loop_at(112);
  ASSERT_EQ(this->peaks_.size(), 2u);
  EXPECT_NEAR(this->peaks_[1], HALF_SCALE_PEAK_DB, 0.001f);
}

TEST_F(SpeakerLevelTest, AudioFromAPlayThatOutlivedAStopIsNotMeasured) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running();

  // While the output blocks, the speaker is stopped and started again
  this->output_.on_play = [this]() {
    this->level_.stop();
    this->loop_at(32);
    this->output_.set_state(speaker::STATE_STOPPED);
    this->loop_at(48);
    this->level_.start();
    this->loop_at(64);
  };
  const auto loud = repeat(HALF_SCALE_WINDOW, 5);
  EXPECT_EQ(this->level_.play(loud.data(), loud.size()), loud.size());
  this->output_.on_play = nullptr;

  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at(80);
  const auto quiet = repeat({100}, 20);
  this->level_.play(quiet.data(), quiet.size());
  this->output_.report_played(20);
  this->loop_at(96);
  ASSERT_EQ(this->peaks_.size(), 2u);
  EXPECT_TRUE(std::isnan(this->peaks_[0]));
  EXPECT_NEAR(this->peaks_[1], 20.0f * std::log10(100.0f / 32768.0f), 0.001f);
}

TEST_F(SpeakerLevelTest, AFormatChangeWhileRunningRestartsTheOutputWithTheNewFormat) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.setup();
  this->start_running();

  const auto mono = repeat(HALF_SCALE_WINDOW, 5);
  this->level_.play(mono.data(), mono.size());
  this->output_.received.clear();

  // Audio in the new format is refused until the output speaker has it
  this->level_.set_audio_stream_info(audio::AudioStreamInfo(16, 2, 1000));
  const auto stereo = repeat(HALF_SCALE_WINDOW, 10);  // 20 stereo frames
  EXPECT_EQ(this->level_.play(stereo.data(), stereo.size()), 0u);
  this->loop_at(32);
  EXPECT_EQ(this->output_.stops, 1);
  EXPECT_EQ(this->level_.play(stereo.data(), stereo.size()), 0u);
  EXPECT_TRUE(this->output_.received.empty());

  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(48);
  EXPECT_TRUE(this->level_.is_stopped());
  this->loop_at(64);
  EXPECT_EQ(this->output_.starts, 2);
  EXPECT_EQ(this->output_.get_audio_stream_info(), audio::AudioStreamInfo(16, 2, 1000));

  this->output_.set_state(speaker::STATE_RUNNING);
  this->loop_at(80);
  EXPECT_EQ(this->level_.play(stereo.data(), stereo.size()), stereo.size());
  this->output_.report_played(19);
  this->loop_at(96);
  ASSERT_EQ(this->peaks_.size(), 1u);  // only the NAN from the restart; the window is 20 stereo frames
  EXPECT_TRUE(std::isnan(this->peaks_[0]));
  this->output_.report_played(1);
  this->loop_at(112);
  ASSERT_EQ(this->peaks_.size(), 2u);
  EXPECT_NEAR(this->peaks_[1], HALF_SCALE_PEAK_DB, 0.001f);
}

TEST_F(SpeakerLevelTest, AFormatChangeWhileStartingRestartsTheOutput) {
  this->level_.setup();
  this->level_.start();
  this->loop_at(0);
  this->level_.set_audio_stream_info(audio::AudioStreamInfo(16, 1, 2000));
  this->loop_at(16);
  EXPECT_EQ(this->output_.stops, 1);
  this->loop_at(32);  // the output is still stopped, so the restart goes ahead
  EXPECT_EQ(this->output_.starts, 2);
  EXPECT_EQ(this->output_.get_audio_stream_info(), audio::AudioStreamInfo(16, 1, 2000));
}

TEST_F(SpeakerLevelTest, StartWhileRunningIsANoOp) {
  this->level_.setup();
  this->start_running();
  this->level_.start();
  this->loop_at(32);
  EXPECT_EQ(this->output_.starts, 1);
  EXPECT_TRUE(this->level_.is_running());
}

TEST_F(SpeakerLevelTest, StopWhileStartingStopsTheOutput) {
  this->level_.setup();
  this->level_.start();
  this->loop_at(0);
  this->level_.stop();
  this->loop_at(16);
  EXPECT_EQ(this->output_.stops, 1);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(32);
  EXPECT_TRUE(this->level_.is_stopped());
}

TEST_F(SpeakerLevelTest, GivesUpWhenTheOutputNeverStartsOrStops) {
  this->level_.setup();
  this->level_.start();
  this->loop_at(0);
  this->loop_at(5000);
  EXPECT_EQ(this->output_.stops, 0);
  this->loop_at(5001);
  EXPECT_EQ(this->output_.stops, 1);

  this->output_.set_state(speaker::STATE_STARTING);  // stuck, never reaching stopped
  this->loop_at(10001);
  EXPECT_FALSE(this->level_.is_stopped());
  this->loop_at(10002);
  EXPECT_TRUE(this->level_.is_stopped());
}

TEST_F(SpeakerLevelTest, LeavesStreamsItCantReadUnmeasured) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.set_audio_stream_info(audio::AudioStreamInfo(8, 1, 1000));
  this->level_.setup();
  this->start_running();

  const std::vector<uint8_t> data(40, 0x7F);
  EXPECT_EQ(this->level_.play(data.data(), data.size()), data.size());
  this->output_.report_played(40);
  this->loop_at(32);
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(48);
  EXPECT_TRUE(this->level_.is_stopped());
  EXPECT_TRUE(this->peaks_.empty());
}

TEST_F(SpeakerLevelTest, WithoutSensorsItOnlyPassesAudioThrough) {
  this->level_.setup();
  this->start_running();
  const auto data = repeat(HALF_SCALE_WINDOW, 5);
  EXPECT_EQ(this->level_.play(data.data(), data.size()), data.size());
  this->output_.report_played(20);
  this->loop_at(32);
  EXPECT_EQ(this->output_.received, data);
}

TEST_F(SpeakerLevelTest, WarnsWhenWindowsAreDropped) {
  this->level_.set_peak_sensor(&this->peak_);
  this->level_.set_measurement_duration(1000);  // room for 4 windows of 1000 frames
  this->level_.setup();
  this->start_running();

  const auto data = repeat({1000}, 5000);
  this->level_.play(data.data(), data.size());
  this->output_.set_state(speaker::STATE_STOPPED);
  this->loop_at(32);
  EXPECT_TRUE(this->level_.is_stopped());
  ASSERT_EQ(this->peaks_.size(), 1u);
  EXPECT_TRUE(std::isnan(this->peaks_[0]));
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
  this->loop_at(0);
  EXPECT_EQ(this->output_.get_audio_stream_info(), audio::AudioStreamInfo(24, 2, 48000));
}

}  // namespace esphome::speaker_level::testing
