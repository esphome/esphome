#ifdef USE_HOST
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/host/preferences.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/media_player/media_player.h"
#include "esphome/components/media_source/media_source.h"
#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

// Compile the ESP32-only player in this translation unit against the FreeRTOS queue double in __sdk.
#define USE_ESP32
#define USE_SPEAKER_SOURCE_MEDIA_PLAYER_ON_OFF
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise production code with the host FreeRTOS double.
#include "esphome/components/speaker_source/speaker_source_media_player.cpp"

namespace esphome::speaker_source::testing {

using media_player::MediaPlayerCommand;
using media_source::MediaSourceCommand;
using media_source::MediaSourceState;

/// A source that records what the player asks of it; the test decides when it reports a state.
class FakeSource : public media_source::MediaSource {
 public:
  bool play_uri(const std::string &uri) override {
    this->played.push_back(uri);
    return true;
  }
  void handle_command(MediaSourceCommand command) override {
    this->commands.push_back(command);
    if (command == MediaSourceCommand::STOP && this->idle_on_stop)
      this->set_state_(MediaSourceState::IDLE);
  }
  bool can_handle(const std::string &uri) const override { return this->handles_uris; }
  bool has_internal_playlist() const override { return this->internal_playlist; }
  void report(MediaSourceState state) { this->set_state_(state); }

  std::vector<std::string> played;
  std::vector<MediaSourceCommand> commands;
  bool handles_uris{true};
  bool idle_on_stop{false};
  bool internal_playlist{false};
};

class FakeSpeaker : public speaker::Speaker {
 public:
  size_t play(const uint8_t *data, size_t length) override { return length; }
  void start() override { this->state_ = speaker::STATE_RUNNING; }
  void stop() override {
    this->stops++;
    this->state_ = speaker::STATE_STOPPED;
  }
  void drain() override {
    if (!this->supports_idle) {
      speaker::Speaker::drain();
    } else if (this->is_running()) {
      this->state_ = speaker::STATE_IDLE;
    }
  }
  bool has_buffered_data() const override { return this->buffered; }
  void report_played() { this->audio_output_callback_(480, 0); }

  int stops{0};
  bool supports_idle{false};
  bool buffered{false};
};

class SpeakerSourceStop : public ::testing::Test {
 protected:
  void SetUp() override {
    host::setup_preferences();
    queue_test::sent.clear();
    this->player_.set_volume_increment(0.05f);
    this->player_.set_volume_initial(0.5f);
    this->player_.set_volume_min(0.0f);
    this->player_.set_volume_max(1.0f);
    this->player_.set_speaker(MEDIA_PIPELINE, &this->speaker_);
    this->player_.add_media_source(MEDIA_PIPELINE, &this->source_);
    this->player_.call();  // setup()
  }
  // Runs the callbacks the player deferred while it is still alive
  void TearDown() override { App.scheduler.call(millis()); }

  /// Runs the player's loop enough times to drain the commands it queues for itself.
  void run_loop() {
    for (int i = 0; i < 4; i++)
      this->player_.call();
  }
  void play(const std::string &uri) {
    this->player_.make_call().set_media_url(uri).perform();
    this->run_loop();
  }
  void enqueue(const std::string &uri) {
    this->player_.make_call().set_media_url(uri).set_command(media_player::MEDIA_PLAYER_COMMAND_ENQUEUE).perform();
    this->run_loop();
  }
  void command(MediaPlayerCommand command) {
    this->player_.make_call().set_command(command).perform();
    this->run_loop();
  }
  void report(MediaSourceState state) {
    this->source_.report(state);
    this->run_loop();
  }
  /// How many times the player queued a playlist advance for itself.
  size_t playlist_advances() const {
    size_t count = 0;
    for (const auto &item : queue_test::sent) {
      MediaPlayerControlCommand command;
      std::memcpy(&command, item.data(), sizeof(command));
      if (command.type == MediaPlayerControlCommand::PLAYLIST_ADVANCE)
        count++;
    }
    return count;
  }

  FakeSpeaker speaker_;
  FakeSource source_;
  SpeakerSourceMediaPlayer player_;
};

TEST_F(SpeakerSourceStop, StopReachesASourceThatHasNotStartedYet) {
  this->play("http://a");
  ASSERT_EQ(this->source_.played, std::vector<std::string>{"http://a"});
  ASSERT_EQ(this->source_.get_state(), MediaSourceState::IDLE);

  // The source cancels its startup without leaving IDLE, so no state callback follows
  this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
  EXPECT_EQ(this->source_.commands, std::vector<MediaSourceCommand>{MediaSourceCommand::STOP});
  EXPECT_EQ(this->playlist_advances(), 0);
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_IDLE);

  // Nothing is left over from the stop: the next request plays, and its natural end advances the playlist
  this->play("http://b");
  EXPECT_EQ(this->source_.played, (std::vector<std::string>{"http://a", "http://b"}));
  this->report(MediaSourceState::PLAYING);
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_PLAYING);
  this->report(MediaSourceState::IDLE);
  EXPECT_EQ(this->playlist_advances(), 1);
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_IDLE);
}

TEST_F(SpeakerSourceStop, StopOfAStartingSourceThatGoesIdleLater) {
  this->play("http://a");
  // An error before PLAYING advances the playlist past the source but keeps it pending, so the stop still reaches it
  this->report(MediaSourceState::ERROR);
  EXPECT_EQ(this->playlist_advances(), 1);

  this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
  EXPECT_EQ(this->source_.commands, std::vector<MediaSourceCommand>{MediaSourceCommand::STOP});

  // Neither the stop nor the IDLE it causes advances the playlist again
  this->report(MediaSourceState::IDLE);
  EXPECT_EQ(this->playlist_advances(), 1);
  EXPECT_EQ(this->source_.played, std::vector<std::string>{"http://a"});
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_IDLE);
}

TEST_F(SpeakerSourceStop, StopOfAPlayingSourceDoesNotAdvance) {
  for (bool idle_on_stop : {false, true}) {
    SCOPED_TRACE(idle_on_stop ? "IDLE during STOP" : "IDLE after STOP");
    queue_test::sent.clear();
    this->source_.commands.clear();
    this->source_.played.clear();
    this->source_.idle_on_stop = idle_on_stop;

    this->play("http://a");
    this->report(MediaSourceState::PLAYING);
    this->enqueue("http://b");
    ASSERT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_PLAYING);

    this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
    EXPECT_EQ(this->source_.commands, std::vector<MediaSourceCommand>{MediaSourceCommand::STOP});
    if (!idle_on_stop)
      this->report(MediaSourceState::IDLE);
    EXPECT_EQ(this->playlist_advances(), 0);
    EXPECT_EQ(this->source_.played, std::vector<std::string>{"http://a"});
    EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_IDLE);
  }
}

TEST_F(SpeakerSourceStop, StopOfASourceWithItsOwnPlaylistEndsPlayback) {
  this->source_.internal_playlist = true;
  this->play("http://a");
  this->report(MediaSourceState::PLAYING);

  this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
  this->report(MediaSourceState::IDLE);
  EXPECT_EQ(this->playlist_advances(), 0);
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_IDLE);
}

TEST_F(SpeakerSourceStop, AnErrorBeforePlayingDoesNotHoldBackLaterItems) {
  this->source_.idle_on_stop = true;
  this->enqueue("http://a");
  ASSERT_EQ(this->source_.played, std::vector<std::string>{"http://a"});

  // The source cannot open the first item and fails before it reports PLAYING
  this->report(MediaSourceState::ERROR);
  EXPECT_EQ(this->playlist_advances(), 1);

  // An item enqueued after the failure plays instead of waiting behind it
  this->enqueue("http://b");
  EXPECT_EQ(this->source_.played, (std::vector<std::string>{"http://a", "http://b"}));
  EXPECT_EQ(this->source_.commands, std::vector<MediaSourceCommand>{MediaSourceCommand::STOP});
  EXPECT_EQ(this->playlist_advances(), 1);
}

TEST_F(SpeakerSourceStop, NaturalEndAdvancesThePlaylist) {
  this->play("http://a");
  this->report(MediaSourceState::PLAYING);
  this->enqueue("http://b");

  this->report(MediaSourceState::IDLE);
  EXPECT_EQ(this->playlist_advances(), 1);
  EXPECT_EQ(this->source_.played, (std::vector<std::string>{"http://a", "http://b"}));
  EXPECT_TRUE(this->source_.commands.empty());
  // A speaker without idle support finishes at the end of the track
  EXPECT_EQ(this->speaker_.stops, 1);
}

TEST_F(SpeakerSourceStop, NaturalEndKeepsAnIdleSpeakerRunning) {
  this->speaker_.supports_idle = true;
  this->play("http://a");
  this->report(MediaSourceState::PLAYING);
  // The fake source writes no audio, so nothing starts the speaker through play()
  this->speaker_.start();
  this->enqueue("http://b");

  // The speaker drains to idle instead of stopping, and the next track plays on it
  this->report(MediaSourceState::IDLE);
  EXPECT_TRUE(this->speaker_.is_played_out());
  EXPECT_EQ(this->speaker_.stops, 0);
  EXPECT_EQ(this->playlist_advances(), 1);
  EXPECT_EQ(this->source_.played, (std::vector<std::string>{"http://a", "http://b"}));
}

TEST_F(SpeakerSourceStop, StopBeforeTheSpeakerPlaysDropsItsAudio) {
  this->speaker_.supports_idle = true;
  for (bool idle_on_stop : {false, true}) {
    SCOPED_TRACE(idle_on_stop ? "IDLE during STOP" : "IDLE after STOP");
    this->source_.idle_on_stop = idle_on_stop;
    this->play("http://a");
    this->report(MediaSourceState::PLAYING);
    // The speaker holds audio that it can't play yet, for example while the mixer waits for memory
    this->speaker_.start();
    this->speaker_.buffered = true;

    this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
    if (!idle_on_stop)
      this->report(MediaSourceState::IDLE);
    EXPECT_TRUE(this->speaker_.is_stopped());
    this->speaker_.buffered = false;
  }
}

TEST_F(SpeakerSourceStop, StopAfterAnUnplayedTrackEndedDropsItsAudio) {
  this->speaker_.supports_idle = true;
  this->play("http://a");
  this->report(MediaSourceState::PLAYING);
  this->speaker_.start();
  this->speaker_.buffered = true;

  // The whole track fits in the buffer, and it still plays if nothing stops it
  this->report(MediaSourceState::IDLE);
  EXPECT_TRUE(this->speaker_.is_running());

  this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
  EXPECT_TRUE(this->speaker_.is_stopped());
}

TEST_F(SpeakerSourceStop, StopDuringPlaybackKeepsTheSpeakerRunning) {
  this->speaker_.supports_idle = true;
  this->play("http://a");
  this->report(MediaSourceState::PLAYING);
  this->speaker_.start();
  this->speaker_.report_played();

  this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
  this->report(MediaSourceState::IDLE);
  EXPECT_TRUE(this->speaker_.is_played_out());
  EXPECT_EQ(this->speaker_.stops, 0);

  // After a restart the speaker has to play again before a stop leaves it running
  this->speaker_.stop();
  this->play("http://b");
  this->report(MediaSourceState::PLAYING);
  const uint8_t data[4]{};
  this->source_.write_output(data, sizeof(data), 0, this->speaker_.get_audio_stream_info());
  this->speaker_.start();
  this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
  this->report(MediaSourceState::IDLE);
  EXPECT_TRUE(this->speaker_.is_stopped());
}

/// Adds an announcement pipeline with its own speaker and an announcement volume
class SpeakerSourceAnnouncement : public SpeakerSourceStop {
 protected:
  static constexpr float ANNOUNCEMENT_VOLUME = 0.8f;

  void SetUp() override {
    this->player_.set_speaker(ANNOUNCEMENT_PIPELINE, &this->ann_speaker_);
    this->player_.add_media_source(ANNOUNCEMENT_PIPELINE, &this->ann_source_);
    this->player_.set_announcement_volume(ANNOUNCEMENT_VOLUME);
    this->speaker_.supports_idle = true;
    this->ann_speaker_.supports_idle = true;
    SpeakerSourceStop::SetUp();
  }
  void announce(const std::string &uri) {
    this->player_.make_call().set_media_url(uri).set_announcement(true).perform();
    this->run_loop();
  }
  void report_announcement(MediaSourceState state) {
    this->ann_source_.report(state);
    this->run_loop();
  }

  FakeSpeaker ann_speaker_;
  FakeSource ann_source_;
};

TEST_F(SpeakerSourceAnnouncement, VolumeReturnsWhenTheAnnouncementSpeakerGoesIdle) {
  const float media_volume = this->ann_speaker_.get_volume();
  this->announce("http://ann");
  this->report_announcement(MediaSourceState::PLAYING);
  this->ann_speaker_.start();
  EXPECT_FLOAT_EQ(this->ann_speaker_.get_volume(), ANNOUNCEMENT_VOLUME);

  this->report_announcement(MediaSourceState::IDLE);
  ASSERT_TRUE(this->ann_speaker_.is_played_out());
  EXPECT_FLOAT_EQ(this->ann_speaker_.get_volume(), media_volume);
}

TEST_F(SpeakerSourceAnnouncement, StateStaysAnnouncingUntilTheSpeakerPlayedOut) {
  this->announce("http://ann");
  this->report_announcement(MediaSourceState::PLAYING);
  this->ann_speaker_.start();
  ASSERT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_ANNOUNCING);

  // The source is done, but the end of the announcement is still in the speaker's buffer
  this->ann_speaker_.buffered = true;
  this->report_announcement(MediaSourceState::IDLE);
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_ANNOUNCING);

  this->ann_speaker_.buffered = false;
  this->run_loop();
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_IDLE);
}

TEST_F(SpeakerSourceAnnouncement, StateStaysAnnouncingWhenTheNextAnnouncementIsQueued) {
  this->announce("http://a");
  this->report_announcement(MediaSourceState::PLAYING);
  ASSERT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_ANNOUNCING);
  int state_changes = 0;
  this->player_.add_on_state_callback([&state_changes](media_player::MediaPlayerState /*state*/) { state_changes++; });

  // The announcement ends, and the next one arrives before the player's loop runs
  this->ann_source_.report(MediaSourceState::IDLE);
  this->announce("http://b");
  EXPECT_EQ(state_changes, 0);
  EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_ANNOUNCING);
  EXPECT_EQ(this->ann_source_.played, (std::vector<std::string>{"http://a", "http://b"}));
}

TEST_F(SpeakerSourceAnnouncement, IdleMediaSpeakerDoesNotCountAsPlaying) {
  this->play("http://a");
  this->report(MediaSourceState::PLAYING);
  this->speaker_.start();
  this->report(MediaSourceState::IDLE);
  ASSERT_TRUE(this->speaker_.is_played_out());

  // Nothing is audible, so the announcement uses its own volume
  this->announce("http://ann");
  EXPECT_FLOAT_EQ(this->ann_speaker_.get_volume(), ANNOUNCEMENT_VOLUME);
}

TEST_F(SpeakerSourceAnnouncement, StopOfOnePipelineKeepsTheAudioOfTheOther) {
  for (bool stop_announcement : {false, true}) {
    SCOPED_TRACE(stop_announcement ? "stop the announcement" : "stop the media");
    this->play("http://a");
    this->report(MediaSourceState::PLAYING);
    this->announce("http://ann");
    this->report_announcement(MediaSourceState::PLAYING);
    // Neither speaker can play yet
    this->speaker_.start();
    this->ann_speaker_.start();

    this->player_.make_call()
        .set_command(media_player::MEDIA_PLAYER_COMMAND_STOP)
        .set_announcement(stop_announcement)
        .perform();
    this->run_loop();
    (stop_announcement ? this->ann_source_ : this->source_).report(MediaSourceState::IDLE);
    this->run_loop();
    EXPECT_EQ(this->speaker_.is_stopped(), !stop_announcement);
    EXPECT_EQ(this->ann_speaker_.is_stopped(), stop_announcement);

    // Leave both pipelines idle for the next case
    this->report(MediaSourceState::IDLE);
    this->report_announcement(MediaSourceState::IDLE);
  }
}

TEST_F(SpeakerSourceStop, SourceErrorIsLoggedOnce) {
  for (bool started : {true, false}) {
    SCOPED_TRACE(started ? "error after PLAYING" : "error before PLAYING");
    this->play("http://a");
    if (started)
      this->report(MediaSourceState::PLAYING);

    const uint32_t baud_rate = logger::global_logger->get_baud_rate();
    logger::global_logger->set_baud_rate(115200);
    ::testing::internal::CaptureStdout();
    this->report(MediaSourceState::ERROR);
    // The source stays in ERROR until the next play or stop, across many loop passes
    for (int i = 0; i < 10; i++)
      this->run_loop();
    const std::string log = ::testing::internal::GetCapturedStdout();
    logger::global_logger->set_baud_rate(baud_rate);

    size_t count = 0;
    for (size_t pos = log.find("Media source error"); pos != std::string::npos;
         pos = log.find("Media source error", pos + 1))
      count++;
    EXPECT_EQ(count, 1u) << log;
    EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_IDLE);

    // Leave the source idle for the next case
    this->command(media_player::MEDIA_PLAYER_COMMAND_STOP);
    this->report(MediaSourceState::IDLE);
  }
}

/// Enables on/off and records the states the player publishes
class SpeakerSourceOnOff : public SpeakerSourceAnnouncement {
 protected:
  void SetUp() override {
    this->player_.set_on_off_enabled(true);
    SpeakerSourceAnnouncement::SetUp();
    this->source_.idle_on_stop = true;
    this->ann_source_.idle_on_stop = true;
    this->player_.add_on_state_callback([this](media_player::MediaPlayerState state) {
      this->states_.emplace_back(media_player::media_player_state_to_string(state));
      if (this->turn_off_on_idle_ && state == media_player::MEDIA_PLAYER_STATE_IDLE)
        this->player_.make_call().set_command(media_player::MEDIA_PLAYER_COMMAND_TURN_OFF).perform();
    });
  }
  /// The states published since the last call
  std::vector<std::string> take_states() { return std::exchange(this->states_, {}); }

  std::vector<std::string> states_;
  bool turn_off_on_idle_{false};
};

TEST_F(SpeakerSourceOnOff, PlaybackFromOffIsNotIdleBeforeItStarts) {
  using States = std::vector<std::string>;
  ASSERT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_OFF);

  this->play("http://a");
  EXPECT_EQ(this->take_states(), (States{"ON"}));
  this->report(MediaSourceState::PLAYING);
  EXPECT_EQ(this->take_states(), (States{"PLAYING"}));
  this->report(MediaSourceState::IDLE);
  EXPECT_EQ(this->take_states(), (States{"IDLE"}));
  this->command(media_player::MEDIA_PLAYER_COMMAND_TURN_OFF);
  EXPECT_EQ(this->take_states(), (States{"OFF"}));

  this->announce("http://ann");
  EXPECT_EQ(this->take_states(), (States{"ON"}));
  this->report_announcement(MediaSourceState::PLAYING);
  EXPECT_EQ(this->take_states(), (States{"ANNOUNCING"}));
  this->report_announcement(MediaSourceState::IDLE);
  EXPECT_EQ(this->take_states(), (States{"IDLE"}));
}

TEST_F(SpeakerSourceOnOff, TurningOffOnIdleLetsPlaybackFinish) {
  this->turn_off_on_idle_ = true;
  // More than once: a turn-off left over from the previous playback must not stop the next one
  for (int i = 0; i < 2; i++) {
    SCOPED_TRACE(i);
    // Turning off stops both sources, so each playback starts with nothing recorded
    this->source_.commands.clear();
    this->play("http://a");
    this->report(MediaSourceState::PLAYING);
    EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_PLAYING);
    EXPECT_TRUE(this->source_.commands.empty());
    this->report(MediaSourceState::IDLE);
    EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_OFF);

    this->ann_source_.commands.clear();
    this->announce("http://ann");
    this->report_announcement(MediaSourceState::PLAYING);
    EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_ANNOUNCING);
    EXPECT_TRUE(this->ann_source_.commands.empty());
    this->report_announcement(MediaSourceState::IDLE);
    EXPECT_EQ(this->player_.state, media_player::MEDIA_PLAYER_STATE_OFF);
  }
}

TEST_F(SpeakerSourceOnOff, GoesIdleWhenNothingStarts) {
  // Turned on without a request
  this->command(media_player::MEDIA_PLAYER_COMMAND_TURN_ON);
  EXPECT_EQ(this->take_states(), (std::vector<std::string>{"ON", "IDLE"}));
  this->command(media_player::MEDIA_PLAYER_COMMAND_TURN_OFF);
  this->take_states();

  // The source cannot open the request
  this->play("http://a");
  this->report(MediaSourceState::ERROR);
  EXPECT_EQ(this->take_states(), (std::vector<std::string>{"ON", "IDLE"}));
  this->command(media_player::MEDIA_PLAYER_COMMAND_TURN_OFF);
  this->take_states();

  // No source can handle the request
  this->source_.handles_uris = false;
  this->play("http://a");
  EXPECT_EQ(this->take_states(), (std::vector<std::string>{"ON", "IDLE"}));
}

}  // namespace esphome::speaker_source::testing
#endif  // USE_HOST
