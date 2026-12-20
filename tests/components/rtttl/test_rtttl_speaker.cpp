#ifdef USE_HOST
#include <gtest/gtest.h>

#include "rtttl_with_speaker.h"
// Same Rtttl layout in every test file, which share the test binary
#define USE_ESP32
#define USE_SPEAKER
#define USE_OUTPUT
#define USE_RTTTL_FINISHED_PLAYBACK_CALLBACK
// The tests' only build of rtttl.cpp, from the component folder, with speaker and output support
// NOLINTNEXTLINE(bugprone-suspicious-include)
#include "rtttl.cpp"

namespace esphome::rtttl::testing {

class RtttlFakeSpeaker : public speaker::Speaker {
 public:
  size_t play(const uint8_t *data, size_t length) override {
    this->written += length;
    return length;
  }
  void start() override {
    this->start_calls++;
    this->state_ = speaker::STATE_RUNNING;
  }
  void stop() override { this->state_ = speaker::STATE_STOPPED; }
  void finish() override { this->finish_calls++; }
  bool has_buffered_data() const override { return false; }

  void set_state(speaker::State state) { this->state_ = state; }

  size_t written{0};
  int start_calls{0};
  int finish_calls{0};
};

static const char SONG[] = "test:d=8,o=5,b=100:c,d";
static const audio::AudioStreamInfo RTTTL_FORMAT(16, 1, 16000);

TEST(RtttlSpeaker, StartsAStoppedSpeaker) {
  RtttlFakeSpeaker speaker;
  speaker.set_audio_stream_info(audio::AudioStreamInfo(16, 2, 48000));
  Rtttl player;
  player.set_speaker(&speaker);
  player.play(StaticSong{SONG});
  player.loop();
  EXPECT_EQ(speaker.start_calls, 1);
  EXPECT_EQ(speaker.get_audio_stream_info(), RTTTL_FORMAT);
  player.loop();
  player.loop();
  EXPECT_GT(speaker.written, 0u);
}

TEST(RtttlSpeaker, PlaysOnAnIdleSpeakerWithTheSameFormat) {
  RtttlFakeSpeaker speaker;
  speaker.set_audio_stream_info(RTTTL_FORMAT);
  speaker.set_volume(1.0f);
  speaker.set_state(speaker::STATE_IDLE);
  Rtttl player;
  player.set_speaker(&speaker);
  player.set_gain(0.5f);
  player.play(StaticSong{SONG});
  player.loop();
  player.loop();
  EXPECT_EQ(speaker.start_calls, 0);
  EXPECT_EQ(speaker.finish_calls, 0);
  EXPECT_FLOAT_EQ(speaker.get_volume(), 0.5f);
  EXPECT_GT(speaker.written, 0u);
}

TEST(RtttlSpeaker, StopsAnIdleSpeakerWithAnotherFormatBeforeStarting) {
  RtttlFakeSpeaker speaker;
  speaker.set_audio_stream_info(audio::AudioStreamInfo(16, 2, 48000));
  speaker.set_state(speaker::STATE_IDLE);
  Rtttl player;
  player.set_speaker(&speaker);
  player.play(StaticSong{SONG});
  // Nothing is written while the speaker still runs in its old format
  player.loop();
  player.loop();
  EXPECT_GE(speaker.finish_calls, 1);
  EXPECT_EQ(speaker.start_calls, 0);
  EXPECT_EQ(speaker.written, 0u);

  speaker.set_state(speaker::STATE_STOPPED);
  player.loop();
  EXPECT_EQ(speaker.start_calls, 1);
  EXPECT_EQ(speaker.get_audio_stream_info(), RTTTL_FORMAT);
  player.loop();
  player.loop();
  EXPECT_GT(speaker.written, 0u);
}

TEST(RtttlSpeaker, WaitsForASpeakerThatIsStillPlaying) {
  RtttlFakeSpeaker speaker;
  speaker.set_audio_stream_info(RTTTL_FORMAT);
  speaker.set_state(speaker::STATE_RUNNING);
  Rtttl player;
  player.set_speaker(&speaker);
  player.play(StaticSong{SONG});
  player.loop();
  player.loop();
  EXPECT_EQ(speaker.start_calls, 0);
  EXPECT_EQ(speaker.finish_calls, 0);
  EXPECT_EQ(speaker.written, 0u);
}

TEST(RtttlSpeaker, RestartsASpeakerThatStopsBeforeTheFirstWrite) {
  RtttlFakeSpeaker speaker;
  speaker.set_audio_stream_info(RTTTL_FORMAT);
  speaker.set_state(speaker::STATE_IDLE);
  Rtttl player;
  player.set_speaker(&speaker);
  player.play(StaticSong{SONG});
  // Takes the idle speaker and reads the first note
  player.loop();
  // A queued finish or a timeout stops the speaker before rtttl writes
  speaker.set_state(speaker::STATE_STOPPED);
  player.loop();
  player.loop();
  EXPECT_EQ(speaker.start_calls, 1);
  EXPECT_EQ(speaker.written, 0u);
  // The first note was kept, so it is written as soon as the speaker runs again
  player.loop();
  EXPECT_GT(speaker.written, 0u);
  EXPECT_TRUE(player.is_playing());
}

class RtttlFakeOutput : public output::FloatOutput {
 public:
  void write_state(float state) override { this->level = state; }
  float level{0.0f};
};

// No notes, so the first loop() after the 1 ms start delay finishes the song
static const char EMPTY_SONG[] = "empty:d=4,o=5,b=100:";

TEST(RtttlOutput, ReplaysASongStartedWhenTheLastOneFinished) {
  RtttlFakeOutput output;
  Rtttl player;
  player.set_output(&output);
  int finished = 0;
  player.add_on_finished_playback_callback([&player, &finished]() {
    if (++finished == 1)
      player.play(StaticSong{SONG});
  });
  player.play(StaticSong{EMPTY_SONG});
  delay(2);
  player.loop();
  EXPECT_EQ(finished, 1);
  EXPECT_TRUE(player.is_playing());
  // The replayed song is on its first note, not finished again
  delay(2);
  player.loop();
  EXPECT_EQ(finished, 1);
  EXPECT_TRUE(player.is_playing());
  EXPECT_GT(output.level, 0.0f);
}

TEST(RtttlOutput, ReplaysASongStartedWhenStopped) {
  RtttlFakeOutput output;
  Rtttl player;
  player.set_output(&output);
  int finished = 0;
  player.add_on_finished_playback_callback([&player, &finished]() {
    if (++finished == 1)
      player.play(StaticSong{SONG});
  });
  player.play(StaticSong{SONG});
  player.stop();
  EXPECT_EQ(finished, 1);
  EXPECT_TRUE(player.is_playing());
  delay(2);
  player.loop();
  EXPECT_EQ(finished, 1);
  EXPECT_TRUE(player.is_playing());
  EXPECT_GT(output.level, 0.0f);
}

}  // namespace esphome::rtttl::testing
#endif  // USE_HOST
