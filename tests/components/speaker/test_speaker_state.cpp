#ifdef USE_HOST
#include <gtest/gtest.h>

#include "esphome/components/audio/audio.h"
#include "esphome/components/audio_dac/audio_dac.h"
#include "esphome/core/helpers.h"

// Same Speaker layout as the speaker_source tests, which share the test binary
#define USE_ESP32
#include "esphome/components/speaker/speaker.h"

namespace esphome::speaker::testing {

class FakeSpeaker : public Speaker {
 public:
  size_t play(const uint8_t *data, size_t length) override {
    this->buffered = true;
    return length;
  }
  void start() override {}
  void stop() override { this->stop_calls++; }
  void finish() override { this->finish_calls++; }
  bool has_buffered_data() const override { return this->buffered; }

  void set_state(State state) { this->state_ = state; }
  void notify_started() { this->notify_audio_dacs_started_(); }
  void notify_started(uint32_t sample_rate) { this->notify_audio_dacs_started_(sample_rate); }

  bool buffered{false};
  int stop_calls{0};
  int finish_calls{0};
};

// Volume and mute stubs, which every DAC must provide
class StubAudioDac : public audio_dac::AudioDac {
 public:
  bool set_mute_off() override { return true; }
  bool set_mute_on() override { return true; }
  bool set_volume(float volume) override { return true; }
  bool is_muted() override { return false; }
  float volume() override { return 0.0f; }
};

// Overrides only on_audio_started(), like DACs that do not need the rate
class PlainAudioDac : public StubAudioDac {
 public:
  void on_audio_started() override { this->started_calls++; }

  int started_calls{0};
};

// Takes the sample rate
class RateAudioDac : public StubAudioDac {
 public:
  void on_audio_started(uint32_t sample_rate) override {
    this->sample_rate = sample_rate;
    this->started_calls++;
  }

  uint32_t sample_rate{0};
  int started_calls{0};
};

// Holds audio in flight outside has_buffered_data()
class InFlightSpeaker : public FakeSpeaker {
 public:
  bool in_flight{false};

 protected:
  bool has_unplayed_audio() const override { return this->in_flight; }
};

TEST(SpeakerState, StateQueries) {
  struct Case {
    State state;
    bool running;
    bool idle;
    bool stopped;
  };
  static constexpr Case CASES[] = {
      {STATE_STOPPED, false, false, true},   {STATE_STARTING, false, false, false}, {STATE_RUNNING, true, false, false},
      {STATE_STOPPING, false, false, false}, {STATE_IDLE, true, true, false},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(static_cast<int>(c.state));
    FakeSpeaker speaker;
    speaker.set_state(c.state);
    EXPECT_EQ(speaker.is_running(), c.running);
    EXPECT_EQ(speaker.is_played_out(), c.idle);
    EXPECT_EQ(speaker.is_stopped(), c.stopped);
  }
}

TEST(SpeakerState, AudioWrittenWhileIdleIsNotIdle) {
  FakeSpeaker speaker;
  speaker.set_state(STATE_IDLE);
  const uint8_t data[4] = {};
  speaker.play(data, sizeof(data));
  EXPECT_FALSE(speaker.is_played_out());
  EXPECT_TRUE(speaker.is_running());
}

TEST(SpeakerState, IdleUsesTheSpeakersUnplayedAudio) {
  InFlightSpeaker speaker;
  speaker.set_state(STATE_IDLE);
  EXPECT_TRUE(speaker.is_played_out());
  speaker.in_flight = true;
  EXPECT_FALSE(speaker.is_played_out());
}

TEST(SpeakerState, DrainFinishesASpeakerWithoutIdleSupport) {
  FakeSpeaker speaker;
  speaker.drain();
  EXPECT_EQ(speaker.finish_calls, 1);
  EXPECT_EQ(speaker.stop_calls, 0);
}

TEST(SpeakerState, StartPassesTheSampleRateAndStillCallsOnAudioStarted) {
  FakeSpeaker speaker;
  PlainAudioDac plain_dac;
  RateAudioDac rate_dac;
  audio_dac::AudioDac *const dacs[] = {&plain_dac, &rate_dac};
  speaker.set_audio_dacs(dacs, 2);
  for (uint32_t sample_rate : {48000u, 44100u}) {
    SCOPED_TRACE(sample_rate);
    speaker.set_audio_stream_info(audio::AudioStreamInfo(16, 2, sample_rate));
    speaker.notify_started();
    EXPECT_EQ(rate_dac.sample_rate, sample_rate);
  }
  EXPECT_EQ(plain_dac.started_calls, 2);
  EXPECT_EQ(rate_dac.started_calls, 2);
}

TEST(SpeakerState, StartPassesTheClockRateWhenTheStreamHasChanged) {
  FakeSpeaker speaker;
  RateAudioDac rate_dac;
  audio_dac::AudioDac *const dacs[] = {&rate_dac};
  speaker.set_audio_dacs(dacs, 1);
  speaker.set_audio_stream_info(audio::AudioStreamInfo(16, 2, 48000));
  speaker.notify_started(44100);
  EXPECT_EQ(rate_dac.sample_rate, 44100u);
}

}  // namespace esphome::speaker::testing
#endif  // USE_HOST
