#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/audio/audio_transfer_buffer.h"
#include "esphome/components/media_player/media_player.h"
#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "esphome/core/string_ref.h"

// The voice assistant builds for the ESP32 only, and the API messages it uses exist only in a build that has it.
// These stand-ins replace what it talks to, so that the production state machine compiles and runs on the host.

namespace esphome::api {

namespace enums {
enum VoiceAssistantEvent : uint32_t {
  VOICE_ASSISTANT_ERROR = 0,
  VOICE_ASSISTANT_RUN_START = 1,
  VOICE_ASSISTANT_RUN_END = 2,
  VOICE_ASSISTANT_STT_START = 3,
  VOICE_ASSISTANT_STT_END = 4,
  VOICE_ASSISTANT_INTENT_START = 5,
  VOICE_ASSISTANT_INTENT_END = 6,
  VOICE_ASSISTANT_TTS_START = 7,
  VOICE_ASSISTANT_TTS_END = 8,
  VOICE_ASSISTANT_WAKE_WORD_START = 9,
  VOICE_ASSISTANT_WAKE_WORD_END = 10,
  VOICE_ASSISTANT_STT_VAD_START = 11,
  VOICE_ASSISTANT_STT_VAD_END = 12,
  VOICE_ASSISTANT_WAKE_WORD_REJECTED = 13,
  VOICE_ASSISTANT_TTS_STREAM_START = 98,
  VOICE_ASSISTANT_TTS_STREAM_END = 99,
  VOICE_ASSISTANT_INTENT_PROGRESS = 100,
};
enum VoiceAssistantTimerEvent : uint32_t {
  VOICE_ASSISTANT_TIMER_STARTED = 0,
  VOICE_ASSISTANT_TIMER_UPDATED = 1,
  VOICE_ASSISTANT_TIMER_CANCELLED = 2,
  VOICE_ASSISTANT_TIMER_FINISHED = 3,
};
}  // namespace enums

struct VoiceAssistantAudioSettings {
  uint32_t noise_suppression_level{0};
  uint32_t auto_gain{0};
  float volume_multiplier{0.0f};
};
struct VoiceAssistantRequest {
  bool start{false};
  StringRef conversation_id{};
  uint32_t flags{0};
  VoiceAssistantAudioSettings audio_settings{};
  StringRef wake_word_phrase{};
  StringRef wake_word_id{};
  uint32_t wake_word_audio_bytes{0};
  uint32_t wake_word_audio_bytes2{0};
  float wake_word_probability{0};
  float wake_word_probability_cutoff{0};
};
struct VoiceAssistantEventData {
  StringRef name{};
  StringRef value{};
};
struct VoiceAssistantEventResponse {
  enums::VoiceAssistantEvent event_type{};
  std::vector<VoiceAssistantEventData> data{};
};
struct VoiceAssistantAudio {
  const uint8_t *data{nullptr};
  uint16_t data_len{0};
  bool end{false};
  const uint8_t *data2{nullptr};
  uint16_t data2_len{0};
};
struct VoiceAssistantTimerEventResponse {
  enums::VoiceAssistantTimerEvent event_type{};
  StringRef timer_id{};
  StringRef name{};
  uint32_t total_seconds{0};
  uint32_t seconds_left{0};
  bool is_active{false};
};
struct VoiceAssistantAnnounceRequest {
  StringRef media_id{};
  StringRef text{};
  StringRef preannounce_media_id{};
  bool start_conversation{false};
};
struct VoiceAssistantAnnounceFinished {
  bool success{false};
};

/// Home Assistant's side of the connection: it records what the voice assistant sends.
class VoiceAssistantTestConnection {
 public:
  bool send_message(const VoiceAssistantRequest &msg) {
    if (this->refuse_messages || (msg.start ? this->reject_start : this->reject_stop))
      return false;
    if (!msg.start && this->stop_fills_buffer)
      this->reject_start = true;
    this->requests.push_back({msg.start, msg.flags});
    return true;
  }
  bool send_message(const VoiceAssistantAudio &msg) {
    if (this->refuse_messages)
      return false;
    this->audio_bytes += msg.data_len;
    this->audio2_bytes += msg.data2_len;
    this->audio_ends += msg.end ? 1 : 0;
    return true;
  }
  bool send_message(const VoiceAssistantAnnounceFinished &msg) {
    this->announcements_finished++;
    return true;
  }
  const char *get_name() const { return "test"; }
  const char *get_peername_to(std::span<char, socket::SOCKADDR_STR_LEN> buf) const { return "test"; }

  struct Request {
    bool start;
    uint32_t flags;
  };
  std::vector<Request> requests;
  bool reject_start{false};
  bool reject_stop{false};
  bool stop_fills_buffer{false};
  size_t audio_bytes{0};
  size_t audio2_bytes{0};
  /// How many times the device told Home Assistant that the audio has ended.
  int audio_ends{0};
  int announcements_finished{0};
  /// The connection's send buffer is full: a message is refused until this is cleared.
  bool refuse_messages{false};
};

}  // namespace esphome::api

namespace esphome::microphone {

class VoiceAssistantTestMicrophoneSource {
 public:
  template<typename F> void add_data_callback(F &&callback) { this->callback_ = std::forward<F>(callback); }
  void start() { this->enabled_ = true; }
  void stop() { this->enabled_ = false; }
  bool is_running() const { return this->enabled_ && this->microphone_up_; }
  bool is_stopped() const { return !this->is_running(); }
  /// Whether the source wants audio, even while its microphone is still starting.
  bool is_enabled() const { return this->enabled_; }
  /// Holds the microphone in its start, as when the driver fails and retries, until set back to true.
  void set_microphone_up(bool up) { this->microphone_up_ = up; }

  void capture(const std::vector<uint8_t> &samples) { this->callback_(AudioCapture{samples, {}}); }

 protected:
  std::function<void(const AudioCapture &)> callback_;
  bool enabled_{false};
  bool microphone_up_{true};
};

}  // namespace esphome::microphone

namespace esphome::ring_buffer {

class VoiceAssistantTestRingBuffer {
 public:
  static std::unique_ptr<VoiceAssistantTestRingBuffer> create(size_t len, uint8_t write_alignment) {
    return std::make_unique<VoiceAssistantTestRingBuffer>();
  }
  size_t write(const void *data, size_t len) {
    const auto *bytes = static_cast<const uint8_t *>(data);
    this->bytes.insert(this->bytes.end(), bytes, bytes + len);
    return len;
  }
  size_t available() const { return this->bytes.size(); }

  std::vector<uint8_t> bytes;
};

}  // namespace esphome::ring_buffer

namespace esphome::audio {

class VoiceAssistantTestAudioSource {
 public:
  static std::unique_ptr<VoiceAssistantTestAudioSource> create(
      std::shared_ptr<ring_buffer::VoiceAssistantTestRingBuffer> ring_buffer, size_t max_fill_bytes,
      uint8_t alignment_bytes) {
    auto source = std::make_unique<VoiceAssistantTestAudioSource>();
    source->ring_buffer_ = std::move(ring_buffer);
    return source;
  }
  size_t fill(uint32_t ticks_to_wait) {
    if (!this->exposed_.empty())
      return 0;
    this->exposed_.swap(this->ring_buffer_->bytes);
    return this->exposed_.size();
  }
  size_t available() const { return this->exposed_.size(); }
  const uint8_t *data() const { return this->exposed_.data(); }
  void consume(size_t bytes) { this->exposed_.erase(this->exposed_.begin(), this->exposed_.begin() + bytes); }
  void clear_buffered_data() {
    this->exposed_.clear();
    this->ring_buffer_->bytes.clear();
  }

 protected:
  std::shared_ptr<ring_buffer::VoiceAssistantTestRingBuffer> ring_buffer_;
  std::vector<uint8_t> exposed_;
};

}  // namespace esphome::audio

// The real header is empty on the host. These stand in for it, for the wake word audio build of the voice assistant.
namespace esphome::micro_wake_word {

struct DetectionEvent {
  const std::string *id;
  uint8_t average_probability;
  uint8_t probability_cutoff;
};

class WakeWordModel {
 public:
  const std::string &get_id() const { return this->id_; }
  const std::string &get_wake_word() const { return this->id_; }
  std::vector<std::string> get_trained_languages() const { return {}; }
  bool is_enabled() const { return false; }
  void enable() {}
  void disable() {}

 protected:
  std::string id_;
};

class MicroWakeWord {
 public:
  template<typename F> void add_on_wake_word_detected_callback(F &&callback) {
    this->callback_ = std::forward<F>(callback);
  }
  bool is_running() const { return true; }
  std::vector<WakeWordModel *> get_wake_words() { return {}; }
  void detect() { this->callback_(DetectionEvent{nullptr, 255, 128}); }

 protected:
  std::function<void(const DetectionEvent &)> callback_;
};

}  // namespace esphome::micro_wake_word

#define USE_VOICE_ASSISTANT
#define USE_MICRO_WAKE_WORD
#define USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
#define USE_VOICE_ASSISTANT_EVENT_CALLBACK
#define USE_VOICE_ASSISTANT_TEXT_EVENT_CALLBACK
#ifndef USE_MEDIA_PLAYER
#define USE_MEDIA_PLAYER
#endif
#define APIConnection VoiceAssistantTestConnection
#define MicrophoneSource VoiceAssistantTestMicrophoneSource
#define RingBuffer VoiceAssistantTestRingBuffer
#define RingBufferAudioSource VoiceAssistantTestAudioSource
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the production state machine with the stand-ins above.
#include "esphome/components/voice_assistant/voice_assistant.cpp"
#undef APIConnection
#undef MicrophoneSource
#undef RingBuffer
#undef RingBufferAudioSource

namespace esphome::voice_assistant::testing {

using api::enums::VoiceAssistantEvent;
using TriggerEvent = voice_assistant::VoiceAssistantEvent;
using media_player::MediaPlayerState;

// Short, so that a test can wait for it.
static constexpr uint32_t PLAYBACK_START_TIMEOUT_MS = 20;
// For work that a test hands to the scheduler; not an id of the voice assistant.
static constexpr uint32_t TEST_TIMEOUT_ID = 100;

/// A media player that records what it is asked to play; the test decides when it reports a state.
class FakeMediaPlayer : public media_player::MediaPlayer {
 public:
  media_player::MediaPlayerTraits get_traits() override { return {}; }
  void control(const media_player::MediaPlayerCall &call) override {
    if (call.get_media_url().has_value())
      this->urls.push_back(call.get_media_url().value());
    if (call.get_command() == media_player::MEDIA_PLAYER_COMMAND_STOP)
      this->stops++;
  }
  void report(MediaPlayerState new_state) {
    this->state = new_state;
    this->publish_state();
  }

  std::vector<std::string> urls;
  int stops{0};
};

class VoiceAssistantStateMachine : public ::testing::Test {
 protected:
  /// Hook for a fixture that configures more than the base setup before the component's setup() runs.
  virtual void configure() {}
  void SetUp() override {
    this->va_.set_microphone_source(&this->mic_);
    this->va_.set_micro_wake_word(&this->wake_word_);
    this->configure();
    this->va_.set_media_player(&this->player_);
    this->va_.set_use_wake_word(true);
    this->va_.set_noise_suppression_level(0);
    this->va_.set_auto_gain(0);
    this->va_.set_volume_multiplier(1.0f);
    this->va_.set_conversation_timeout(300000);
    this->va_.set_tts_playback_start_timeout(PLAYBACK_START_TIMEOUT_MS);
    this->va_.add_on_event_callback([this](TriggerEvent event) { this->events_.push_back(event); });
    this->va_.add_on_text_event_callback(
        [this](TriggerEvent event, const std::string &) { this->text_events_.push_back(event); });
    this->va_.call();  // setup()
    this->va_.client_subscription(&this->connection_, true);
    this->run_loop();
  }
  // The scheduler outlives the voice assistant: drop its timers and run what it deferred while it is still alive
  void TearDown() override {
    for (uint32_t id : {RESET_CONVERSATION_TIMEOUT_ID, PLAYBACK_TIMEOUT_ID, SPEAKER_IDLE_TIMEOUT_ID,
                        WAKE_WORD_VERDICT_TIMEOUT_ID, RUN_END_TIMEOUT_ID, SUBMIT_TIMEOUT_ID}) {
      App.scheduler.cancel_timeout(&this->va_, id);
    }
    App.scheduler.cancel_interval(&this->va_, TIMER_TICK_INTERVAL_ID);
    App.scheduler.call(millis());
  }

  /// Runs the loop and the scheduler enough times to settle the state machine.
  void run_loop() {
    for (int i = 0; i < 6; i++) {
      this->va_.call();
      App.scheduler.call(millis());
    }
  }
  using EventData = std::initializer_list<std::pair<const char *, const char *>>;
  /// Delivers an event. The loop does not run, as when the next event arrives in the same batch.
  void send(VoiceAssistantEvent type, EventData data = {}) {
    api::VoiceAssistantEventResponse msg;
    msg.event_type = type;
    for (const auto &[name, value] : data)
      msg.data.push_back({StringRef(name), StringRef(value)});
    this->va_.on_event(msg);
  }
  void event(VoiceAssistantEvent type, EventData data = {}) {
    this->send(type, data);
    this->run_loop();
  }
  /// The device asks for a pipeline; Home Assistant accepts it, and the microphone streams.
  void start_pipeline(bool continuous = false) {
    this->va_.request_start(continuous, true);
    this->accept_pipeline();
  }
  void accept_pipeline() {
    this->run_loop();
    this->va_.start_streaming();
    this->run_loop();
  }
  /// Home Assistant hears a command and stops listening.
  void hear_command() {
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_START, {{"url", "http://tts/stream"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_START);
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_VAD_END);
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_END, {{"text", "turn on the light"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_START);
  }
  /// Home Assistant answers with a spoken response and ends its run. The media player has not started yet.
  void respond(bool continue_conversation) {
    this->hear_command();
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
                {{"conversation_id", "abc"}, {"continue_conversation", continue_conversation ? "1" : "0"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_START, {{"text", "Done"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_END, {{"url", "http://tts/response"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  }
  /// Home Assistant starts to stream the response while it still generates it; the media player plays it.
  void stream_response() {
    this->hear_command();
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_PROGRESS, {{"tts_start_streaming", "1"}});
    this->start_playback();
  }
  /// Home Assistant finishes the response that it streams and ends its run.
  void finish_streamed_response(bool continue_conversation) {
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
                {{"conversation_id", "abc"}, {"continue_conversation", continue_conversation ? "1" : "0"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_START, {{"text", "Done"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_END, {{"url", "http://tts/stream"}});
    this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  }
  void start_playback() {
    this->player_.report(MediaPlayerState::MEDIA_PLAYER_STATE_ANNOUNCING);
    this->run_loop();
  }
  void finish_playback() {
    this->player_.report(MediaPlayerState::MEDIA_PLAYER_STATE_IDLE);
    this->run_loop();
  }
  void announce(bool start_conversation) {
    api::VoiceAssistantAnnounceRequest msg;
    msg.media_id = StringRef("http://announcement");
    msg.text = StringRef("Dinner is ready");
    msg.start_conversation = start_conversation;
    this->va_.on_announce(msg);
    this->run_loop();
  }
  void wait_for_playback_start_timeout() {
    delay(PLAYBACK_START_TIMEOUT_MS * 3);
    this->run_loop();
  }

  /// How many times the automations of an event ran.
  std::ptrdiff_t fired(TriggerEvent event) const {
    return std::count(this->events_.begin(), this->events_.end(), event);
  }
  std::ptrdiff_t text_fired(TriggerEvent event) const {
    return std::count(this->text_events_.begin(), this->text_events_.end(), event);
  }
  /// How many pipelines the device asked Home Assistant to start.
  size_t pipelines() const { return this->pipelines(this->connection_); }
  static size_t pipelines(const api::VoiceAssistantTestConnection &connection) {
    return static_cast<size_t>(std::count_if(connection.requests.begin(), connection.requests.end(),
                                             [](const auto &request) { return request.start; }));
  }
  /// How many times the device told Home Assistant to abort.
  std::ptrdiff_t aborts() const {
    return std::count_if(this->connection_.requests.begin(), this->connection_.requests.end(),
                         [](const auto &request) { return !request.start; });
  }
  /// Whether the last pipeline the device asked for uses silence detection.
  bool last_pipeline_uses_silence_detection() const {
    for (auto it = this->connection_.requests.rbegin(); it != this->connection_.requests.rend(); ++it) {
      if (it->start)
        return (it->flags & api::enums::VOICE_ASSISTANT_REQUEST_USE_VAD) != 0;
    }
    ADD_FAILURE() << "no pipeline was requested";
    return false;
  }
  /// The microphone hears something, and the loop has not yet sent it.
  void hear_audio(size_t bytes = 64) { this->mic_.capture(std::vector<uint8_t>(bytes, 1)); }
  /// Home Assistant answers with a spoken response, the media player plays it, and the pipeline ends.
  void finish_with_response() {
    this->respond(false);
    this->start_playback();
    this->finish_playback();
  }
  /// Whether the last pipeline the device asked for starts at the wake word stage.
  bool last_pipeline_waits_for_wake_word() const {
    for (auto it = this->connection_.requests.rbegin(); it != this->connection_.requests.rend(); ++it) {
      if (it->start)
        return (it->flags & api::enums::VOICE_ASSISTANT_REQUEST_USE_WAKE_WORD) != 0;
    }
    ADD_FAILURE() << "no pipeline was requested";
    return false;
  }
  /// Whether microphone audio captured now reaches Home Assistant.
  bool streams_microphone() { return this->streams_microphone(this->connection_); }
  bool streams_microphone(const api::VoiceAssistantTestConnection &connection) {
    const size_t before = connection.audio_bytes;
    this->mic_.capture(std::vector<uint8_t>(64, 1));
    this->run_loop();
    return connection.audio_bytes > before;
  }

  api::VoiceAssistantTestConnection connection_;
  microphone::VoiceAssistantTestMicrophoneSource mic_;
  micro_wake_word::MicroWakeWord wake_word_;
  FakeMediaPlayer player_;
  VoiceAssistant va_;
  std::vector<TriggerEvent> events_;
  std::vector<TriggerEvent> text_events_;
};

TEST_F(VoiceAssistantStateMachine, MicrophoneStreamsOnlyWhileHomeAssistantListens) {
  this->va_.request_start(false, true);
  this->run_loop();
  ASSERT_EQ(this->pipelines(), 1);
  EXPECT_TRUE(this->last_pipeline_waits_for_wake_word());
  // Home Assistant has not accepted the pipeline yet
  EXPECT_FALSE(this->streams_microphone());

  this->va_.start_streaming();
  this->run_loop();
  EXPECT_TRUE(this->streams_microphone());

  this->hear_command();
  EXPECT_FALSE(this->streams_microphone());
  EXPECT_FALSE(this->mic_.is_running());
}

TEST_F(VoiceAssistantStateMachine, ResponseEndsThePipeline) {
  this->start_pipeline();
  this->respond(false);
  EXPECT_EQ(this->player_.urls, std::vector<std::string>{"http://tts/response"});
  EXPECT_TRUE(this->va_.is_running());

  this->start_playback();
  EXPECT_TRUE(this->va_.is_running());
  EXPECT_EQ(this->connection_.announcements_finished, 0);

  this->finish_playback();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->connection_.announcements_finished, 1);
  EXPECT_EQ(this->pipelines(), 1);
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_END), 1);
}

TEST_F(VoiceAssistantStateMachine, PipelineWithoutResponseEndsAtRunEnd) {
  this->start_pipeline();
  this->hear_command();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
              {{"conversation_id", "abc"}, {"continue_conversation", "0"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_TRUE(this->player_.urls.empty());
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_END), 1);
}

TEST_F(VoiceAssistantStateMachine, FollowUpWaitsForTheResponseAndSkipsTheWakeWord) {
  this->start_pipeline();
  this->respond(true);
  this->start_playback();
  // The microphone stays shut while the device speaks
  EXPECT_EQ(this->pipelines(), 1);
  EXPECT_FALSE(this->mic_.is_running());

  this->finish_playback();
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_FALSE(this->last_pipeline_waits_for_wake_word());
  this->va_.start_streaming();
  this->run_loop();
  EXPECT_TRUE(this->streams_microphone());

  // The answer gets a response that asks nothing more
  this->respond(false);
  this->start_playback();
  this->finish_playback();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->pipelines(), 2);
}

TEST_F(VoiceAssistantStateMachine, StreamedResponseStartsTheFollowUpWhenItEnds) {
  this->start_pipeline();
  this->stream_response();
  this->finish_streamed_response(true);
  // The stream plays once, and the microphone stays shut until it ends
  EXPECT_EQ(this->player_.urls, std::vector<std::string>{"http://tts/stream"});
  EXPECT_EQ(this->pipelines(), 1);

  this->finish_playback();
  EXPECT_EQ(this->connection_.announcements_finished, 1);
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_FALSE(this->last_pipeline_waits_for_wake_word());
}

TEST_F(VoiceAssistantStateMachine, StreamedResponseThatStopsEarlyEndsThePipeline) {
  this->start_pipeline();
  this->stream_response();
  // The stream breaks while Home Assistant still generates the response
  this->finish_playback();
  EXPECT_FALSE(this->va_.is_running());

  this->finish_streamed_response(true);
  EXPECT_FALSE(this->va_.is_running());

  // No response is left that can start the follow-up
  this->start_pipeline();
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_TRUE(this->last_pipeline_waits_for_wake_word());
  EXPECT_TRUE(this->streams_microphone());
}

class FollowUpWithoutResponse : public VoiceAssistantStateMachine, public ::testing::WithParamInterface<bool> {};

TEST_P(FollowUpWithoutResponse, OnlyContinuousModeStartsIt) {
  const bool continuous = GetParam();
  this->start_pipeline(continuous);
  this->hear_command();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
              {{"conversation_id", "abc"}, {"continue_conversation", "1"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);

  // Continuous mode asks for the next pipeline by itself, and that pipeline is the follow-up
  if (!continuous) {
    EXPECT_FALSE(this->va_.is_running());
    this->va_.request_start(false, true);
    this->run_loop();
  }
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_EQ(this->last_pipeline_waits_for_wake_word(), !continuous);
}

INSTANTIATE_TEST_SUITE_P(VoiceAssistantStateMachine, FollowUpWithoutResponse, ::testing::Bool());

class UnansweredFollowUp : public VoiceAssistantStateMachine, public ::testing::WithParamInterface<bool> {};

TEST_P(UnansweredFollowUp, NextPipelineWaitsForTheWakeWord) {
  const bool continuous = GetParam();
  this->start_pipeline(continuous);
  this->respond(true);
  this->start_playback();
  this->finish_playback();
  ASSERT_EQ(this->pipelines(), 2);
  this->va_.start_streaming();
  this->run_loop();

  // Nobody answers the question
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_START);
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_START);
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_ERROR,
             {{"code", "stt-no-text-recognized"}, {"message", "No text recognized"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);

  // Continuous mode asks for the next pipeline by itself
  if (!continuous)
    this->va_.request_start(false, true);
  this->run_loop();
  ASSERT_EQ(this->pipelines(), 3);
  EXPECT_TRUE(this->last_pipeline_waits_for_wake_word());
}

INSTANTIATE_TEST_SUITE_P(VoiceAssistantStateMachine, UnansweredFollowUp, ::testing::Bool());

TEST_F(VoiceAssistantStateMachine, AnnouncementReportsWhenItFinished) {
  this->announce(false);
  EXPECT_EQ(this->player_.urls, std::vector<std::string>{"http://announcement"});
  this->start_playback();
  EXPECT_EQ(this->connection_.announcements_finished, 0);

  this->finish_playback();
  EXPECT_EQ(this->connection_.announcements_finished, 1);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->pipelines(), 0);
}

TEST_F(VoiceAssistantStateMachine, AnnouncementWhileListeningStopsTheMicrophone) {
  this->start_pipeline();
  ASSERT_TRUE(this->mic_.is_running());

  this->announce(false);
  EXPECT_FALSE(this->mic_.is_running());
  this->start_playback();
  this->finish_playback();
  EXPECT_EQ(this->connection_.announcements_finished, 1);
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, QuestionDuringAnAnnouncementStartsTheFollowUpWhenItEnds) {
  this->announce(false);
  this->start_playback();

  // The media player goes from one announcement to the next without a state change
  this->announce(true);
  EXPECT_EQ(this->connection_.announcements_finished, 0);
  EXPECT_EQ(this->pipelines(), 0);

  this->finish_playback();
  EXPECT_EQ(this->connection_.announcements_finished, 1);
  ASSERT_EQ(this->pipelines(), 1);
  EXPECT_FALSE(this->last_pipeline_waits_for_wake_word());
}

TEST_F(VoiceAssistantStateMachine, QuestionWithoutIntentStageEndsTheConversation) {
  this->announce(true);
  this->start_playback();
  this->finish_playback();
  ASSERT_EQ(this->pipelines(), 1);
  EXPECT_FALSE(this->last_pipeline_waits_for_wake_word());
  this->va_.start_streaming();
  this->run_loop();

  // Home Assistant only wants the text of the answer, so its run has no intent stage
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_START);
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_START);
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_VAD_END);
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_END, {{"text", "yes"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  EXPECT_FALSE(this->va_.is_running());

  this->va_.request_start(false, true);
  this->run_loop();
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_TRUE(this->last_pipeline_waits_for_wake_word());
}

TEST_F(VoiceAssistantStateMachine, StopDuringResponseCancelsTheFollowUp) {
  this->start_pipeline();
  this->respond(true);
  this->start_playback();

  this->va_.request_stop();
  this->run_loop();
  EXPECT_EQ(this->player_.stops, 1);
  this->finish_playback();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->pipelines(), 1);
}

TEST_F(VoiceAssistantStateMachine, StopWhileTheMicrophoneShutsDownAfterTheCommandAbortsTheRun) {
  this->start_pipeline();
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_STT_VAD_END);
  // The loop has not run, so the microphone is still shutting down
  this->va_.request_stop();
  this->va_.request_stop();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
}

TEST_F(VoiceAssistantStateMachine, ResponseThatNeverPlaysSkipsTheFollowUp) {
  this->start_pipeline();
  this->respond(true);

  this->wait_for_playback_start_timeout();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->connection_.announcements_finished, 1);
  EXPECT_EQ(this->pipelines(), 1);

  this->va_.request_start(false, true);
  this->run_loop();
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_TRUE(this->last_pipeline_waits_for_wake_word());
}

TEST_F(VoiceAssistantStateMachine, ErrorDuringResponseEndsTheResponse) {
  this->start_pipeline();
  this->hear_command();
  // The response fails before the media player starts to play it
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_PROGRESS, {{"tts_start_streaming", "1"}});
  ASSERT_EQ(this->player_.urls, std::vector<std::string>{"http://tts/stream"});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_ERROR, {{"code", "intent-failed"}, {"message", "Failed"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  ASSERT_FALSE(this->va_.is_running());

  // The next pipeline listens past the time at which the lost response had to start playing
  this->start_pipeline();
  this->wait_for_playback_start_timeout();
  EXPECT_TRUE(this->streams_microphone());
  EXPECT_EQ(this->connection_.announcements_finished, 0);
  EXPECT_EQ(this->pipelines(), 2);
}

TEST_F(VoiceAssistantStateMachine, ErrorAfterTheEndOfTextToSpeechIsIgnored) {
  this->start_pipeline();
  this->hear_command();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
              {{"conversation_id", "abc"}, {"continue_conversation", "1"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_START, {{"text", "Which room?"}});
  // The error arrives in the same batch, before the device sends the response to the media player
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_END, {{"url", "http://tts/response"}});
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_ERROR, {{"code", "unexpected"}, {"message", "Failed"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  EXPECT_EQ(this->player_.urls, std::vector<std::string>{"http://tts/response"});
  EXPECT_TRUE(this->va_.is_running());

  // The device has the whole response: it plays it and starts the follow-up
  this->start_playback();
  this->finish_playback();
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_FALSE(this->last_pipeline_waits_for_wake_word());
}

TEST_F(VoiceAssistantStateMachine, DisconnectDuringResponseEndsTheConversation) {
  this->start_pipeline();
  this->respond(true);

  this->va_.client_subscription(&this->connection_, false);
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  this->va_.client_subscription(&this->connection_, true);

  this->wait_for_playback_start_timeout();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->connection_.announcements_finished, 0);
  EXPECT_EQ(this->pipelines(), 1);

  this->va_.request_start(false, true);
  this->run_loop();
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_TRUE(this->last_pipeline_waits_for_wake_word());
}

TEST_F(VoiceAssistantStateMachine, StopWhileStreamingDiscardsTheCommand) {
  this->start_pipeline();
  this->hear_audio();

  this->va_.request_stop();
  this->run_loop();
  // Home Assistant is told to abort, and the audio captured but not sent is never sent
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_bytes, 0);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_EQ(this->pipelines(), 1);
}

TEST_F(VoiceAssistantStateMachine, StopWhileStreamingEndsContinuousMode) {
  this->start_pipeline(true);
  this->va_.request_stop();
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->pipelines(), 1);
}

TEST_F(VoiceAssistantStateMachine, StopBeforeTheMicrophoneStreamsAbortsTheRun) {
  this->va_.request_start(false, true);
  this->run_loop();
  this->va_.request_stop();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, StopWhileTheAnswerIsPendingAbortsTheRun) {
  this->start_pipeline();
  this->hear_command();
  this->va_.request_stop();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  // Home Assistant ends its aborted run
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_TRUE(this->player_.urls.empty());
}

TEST_F(VoiceAssistantStateMachine, SubmitWhileStreamingSendsTheEndOfAudioAndWaitsForTheAnswer) {
  this->start_pipeline();
  this->hear_audio();

  this->va_.request_submit();
  this->run_loop();
  // What the microphone captured goes out first, then the end of audio; the run is not aborted
  EXPECT_EQ(this->connection_.audio_bytes, 64);
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_FALSE(this->streams_microphone());
  // The component waits for Home Assistant
  EXPECT_TRUE(this->va_.is_running());

  // Home Assistant answers what it heard, and the response plays
  this->respond(false);
  EXPECT_EQ(this->player_.urls, std::vector<std::string>{"http://tts/response"});
  this->start_playback();
  this->finish_playback();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_EQ(this->pipelines(), 1);
}

TEST_F(VoiceAssistantStateMachine, SubmitKeepsContinuousMode) {
  this->start_pipeline(true);
  this->va_.request_submit();
  this->run_loop();
  ASSERT_EQ(this->connection_.audio_ends, 1);

  // The next turn starts, as it does when silence ends the command
  this->finish_with_response();
  EXPECT_EQ(this->pipelines(), 2);
}

TEST_F(VoiceAssistantStateMachine, SubmitTwiceSendsTheEndOfAudioOnce) {
  this->start_pipeline();
  this->va_.request_submit();
  // The microphone is still shutting down
  this->va_.request_submit();
  this->run_loop();
  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_TRUE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, SubmitBeforeTheMicrophoneStreamsAbortsTheRun) {
  this->va_.request_start(false, true);
  this->run_loop();
  // Home Assistant has not accepted the pipeline, so there is no command to answer
  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, SubmitWhileTheAnswerIsPendingKeepsTheRun) {
  this->start_pipeline();
  // Home Assistant's own silence detection ended the command before the button was released
  this->hear_command();
  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_TRUE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, SubmitDuringTheResponseLetsItPlay) {
  this->start_pipeline();
  this->respond(false);
  this->start_playback();
  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->player_.stops, 0);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_TRUE(this->va_.is_running());

  this->finish_playback();
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, StopAfterSubmitAbortsTheRun) {
  this->start_pipeline();
  this->va_.request_submit();
  this->run_loop();
  ASSERT_EQ(this->aborts(), 0);

  this->va_.request_stop();
  EXPECT_EQ(this->aborts(), 1);
  // Home Assistant ends its aborted run
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_TRUE(this->player_.urls.empty());
}

TEST_F(VoiceAssistantStateMachine, StopRightAfterSubmitAbortsTheRun) {
  this->start_pipeline();
  this->va_.request_submit();
  // The loop has not run, so the microphone is still shutting down
  this->va_.request_stop();
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
}

TEST_F(VoiceAssistantStateMachine, SubmitRetriesTheEndOfAudioUntilTheConnectionTakesIt) {
  this->start_pipeline();
  this->hear_audio();
  this->connection_.refuse_messages = true;

  this->va_.request_submit();
  this->run_loop();
  // Nothing went out: the submit is neither lost nor turned into a stop
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_TRUE(this->mic_.is_running());
  EXPECT_TRUE(this->va_.is_running());

  this->connection_.refuse_messages = false;
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_bytes, 64);
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_FALSE(this->mic_.is_running());
}

TEST_F(VoiceAssistantStateMachine, StopEndsASubmitThatCouldNotBeSent) {
  this->start_pipeline();
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  ASSERT_TRUE(this->mic_.is_running());

  this->connection_.refuse_messages = false;
  this->va_.request_stop();
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, SubmitThatCannotBeSentStopsAtTheLimit) {
  this->start_pipeline(true);
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  delay(SUBMIT_TIMEOUT_MS * 3 / 5);
  // A repeated submit does not restart the limit
  this->va_.request_submit();
  this->run_loop();
  ASSERT_TRUE(this->mic_.is_running());

  delay(SUBMIT_TIMEOUT_MS / 2);
  // The limit passes before loop() gets to retry, and the connection takes messages again
  this->connection_.refuse_messages = false;
  App.scheduler.call(millis());
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->pipelines(), 1);
}

TEST_F(VoiceAssistantStateMachine, SubmitThatGetsThroughCancelsTheLimit) {
  this->start_pipeline();
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  this->connection_.refuse_messages = false;
  this->run_loop();
  ASSERT_EQ(this->connection_.audio_ends, 1);

  delay(SUBMIT_TIMEOUT_MS + 100);
  this->run_loop();
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_TRUE(this->va_.is_running());
  this->respond(false);
  EXPECT_EQ(this->player_.urls, std::vector<std::string>{"http://tts/response"});
}

enum class SubmitEndedBy { STOP, HOME_ASSISTANT, DISCONNECT };

class SubmitLimit : public VoiceAssistantStateMachine, public ::testing::WithParamInterface<SubmitEndedBy> {};

TEST_P(SubmitLimit, DoesNotReachTheNextRun) {
  this->start_pipeline();
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  this->connection_.refuse_messages = false;
  switch (GetParam()) {
    case SubmitEndedBy::STOP:
      this->va_.request_stop();
      break;
    case SubmitEndedBy::HOME_ASSISTANT:
      this->send(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
      break;
    case SubmitEndedBy::DISCONNECT:
      this->va_.client_subscription(&this->connection_, false);
      this->run_loop();
      this->va_.client_subscription(&this->connection_, true);
      break;
  }
  this->run_loop();
  ASSERT_FALSE(this->va_.is_running());
  this->start_pipeline();
  const auto aborts = this->aborts();

  delay(SUBMIT_TIMEOUT_MS + 100);
  this->run_loop();
  EXPECT_EQ(this->aborts(), aborts);
  EXPECT_TRUE(this->streams_microphone());
}

INSTANTIATE_TEST_SUITE_P(VoiceAssistantStateMachine, SubmitLimit,
                         ::testing::Values(SubmitEndedBy::STOP, SubmitEndedBy::HOME_ASSISTANT,
                                           SubmitEndedBy::DISCONNECT));

TEST_F(VoiceAssistantStateMachine, SubmitWhileIdleDoesNothing) {
  this->va_.request_submit();
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_EQ(this->pipelines(), 0);
}

// A submit that lands before the next cycle streams ends continuous mode, as stop does.
TEST_F(VoiceAssistantStateMachine, SubmitBeforeTheNextCycleStreamsEndsContinuousMode) {
  this->start_pipeline(true);
  this->va_.request_submit();
  this->run_loop();
  this->finish_with_response();
  ASSERT_EQ(this->pipelines(), 2);

  // Home Assistant has not accepted the second pipeline yet
  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_FALSE(this->va_.is_running());
  this->run_loop();
  EXPECT_EQ(this->pipelines(), 2);
}

TEST_F(VoiceAssistantStateMachine, EndOfSpeechFromHomeAssistantReplacesAPendingSubmit) {
  this->start_pipeline();
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  this->connection_.refuse_messages = false;

  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_STT_END, {{"text", "turn on the light"}});
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_TRUE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());

  // The limit does not stop the run that now waits for the response
  delay(SUBMIT_TIMEOUT_MS + 100);
  App.scheduler.call(millis());
  this->run_loop();
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_TRUE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, ErrorEndsAPendingSubmit) {
  this->start_pipeline();
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  this->connection_.refuse_messages = false;

  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_ERROR, {{"code", "stt-stream-failed"}, {"message", "x"}});
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_EQ(this->aborts(), 1);
}

TEST_F(VoiceAssistantStateMachine, AnnouncementEndsAPendingSubmit) {
  this->start_pipeline();
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  this->connection_.refuse_messages = false;

  this->announce(false);
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_EQ(this->connection_.audio_ends, 0);
  delay(SUBMIT_TIMEOUT_MS + 100);
  App.scheduler.call(millis());
  this->run_loop();
  // The limit does not cut the announcement
  EXPECT_EQ(this->player_.stops, 0);
}

TEST_F(VoiceAssistantStateMachine, LateEndOfSpeechAfterSubmitKeepsTheRun) {
  this->start_pipeline();
  this->va_.request_submit();
  this->run_loop();
  // Home Assistant found the end of the command at the same moment
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_VAD_END);
  EXPECT_TRUE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
  this->finish_with_response();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_EQ(this->aborts(), 0);
}

TEST_F(VoiceAssistantStateMachine, StartRightAfterSubmitIsIgnored) {
  this->va_.request_start(false, false);
  this->accept_pipeline();
  this->va_.request_submit();
  this->va_.request_start(false, false);
  this->run_loop();
  EXPECT_EQ(this->pipelines(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 1);
  this->finish_with_response();
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, DisconnectAfterSubmitEndsTheRun) {
  this->start_pipeline();
  this->va_.request_submit();
  this->run_loop();
  this->va_.client_subscription(&this->connection_, false);
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
}

// Push to talk, then a follow-up turn that the device starts. The button ends that turn too.
TEST_F(VoiceAssistantStateMachine, SubmitEndsAFollowUpTurn) {
  this->va_.request_start(false, false);
  this->accept_pipeline();
  this->va_.request_submit();
  this->run_loop();
  this->respond(true);
  this->start_playback();
  this->finish_playback();
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_TRUE(this->last_pipeline_uses_silence_detection());
  this->va_.start_streaming();
  this->run_loop();

  this->hear_audio();
  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_ends, 2);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_TRUE(this->va_.is_running());
}

// The start after a push to talk turn with a follow-up uses the setting of that start again.
TEST_F(VoiceAssistantStateMachine, NextStartUsesItsOwnSilenceDetectionSetting) {
  this->va_.request_start(false, false);
  this->accept_pipeline();
  this->respond(true);
  this->start_playback();
  this->finish_playback();
  ASSERT_EQ(this->pipelines(), 2);
  this->va_.request_stop();
  this->run_loop();
  ASSERT_FALSE(this->va_.is_running());

  this->va_.request_start(false, false);
  this->run_loop();
  ASSERT_EQ(this->pipelines(), 3);
  EXPECT_FALSE(this->last_pipeline_uses_silence_detection());
}

TEST_F(VoiceAssistantStateMachine, SubmitOverUdpAbortsTheRun) {
  this->va_.request_start(false, true);
  this->run_loop();
  // Home Assistant asks for the audio over UDP, as versions from before audio over the API do
  struct sockaddr_storage address{};
  address.ss_family = AF_INET;
  this->va_.start_streaming(&address, 6055);
  this->run_loop();
  ASSERT_TRUE(this->mic_.is_running());

  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_FALSE(this->va_.is_running());
}

class WakeWordAudio : public VoiceAssistantStateMachine {
 protected:
  void configure() override { this->va_.set_wake_word_audio(2000, 10000); }
  /// The device hears its wake word and streams it for Home Assistant to verify.
  void start_with_detection() {
    this->va_.client_subscription(&this->connection_, false);
    this->va_.client_subscription(&this->connection_, true, api::enums::VOICE_ASSISTANT_SUBSCRIBE_WAKE_WORD_AUDIO);
    this->run_loop();
    this->wake_word_.detect();
    this->va_.request_start(false, true);
    this->run_loop();
  }
};

TEST_F(WakeWordAudio, SubmitBeforeTheWakeWordIsAcceptedAbortsTheRun) {
  this->start_with_detection();
  ASSERT_TRUE(this->streams_microphone());

  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(WakeWordAudio, SubmitAfterTheWakeWordIsAcceptedEndsTheAudio) {
  this->start_with_detection();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_WAKE_WORD_END);

  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_EQ(this->connection_.audio_ends, 1);
}

// A wake word run without a verdict stays a stop, also on the second submit.
TEST_F(WakeWordAudio, SubmitTwiceBeforeTheVerdictAbortsOnce) {
  this->start_with_detection();
  this->va_.request_submit();
  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_FALSE(this->va_.is_running());
}

// With wake word audio, the microphone keeps running for the buffer. The submitted run must not stream it.
TEST_F(WakeWordAudio, SubmitStopsTheStreamWhileTheMicrophoneStaysOn) {
  this->start_with_detection();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_WAKE_WORD_END);
  this->va_.request_submit();
  this->run_loop();
  ASSERT_EQ(this->connection_.audio_ends, 1);
  EXPECT_FALSE(this->streams_microphone());
  EXPECT_TRUE(this->va_.is_running());
  EXPECT_EQ(this->aborts(), 0);
}

TEST_F(VoiceAssistantStateMachine, FollowUpEndsAtSilenceEvenWhenTheFirstTurnHadNoSilenceDetection) {
  // The first turn is ended by the user, as with a button that is held
  this->va_.request_start(false, false);
  this->accept_pipeline();
  EXPECT_FALSE(this->last_pipeline_uses_silence_detection());
  this->respond(true);
  this->start_playback();
  this->finish_playback();

  // Nobody asked for the follow-up turn, so nothing but silence can end it
  ASSERT_EQ(this->pipelines(), 2);
  EXPECT_TRUE(this->last_pipeline_uses_silence_detection());
}

class TwoMicrophones : public VoiceAssistantStateMachine {
 protected:
  void configure() override { this->va_.set_microphone_source2(&this->mic2_); }
  microphone::VoiceAssistantTestMicrophoneSource mic2_;
};

TEST_F(TwoMicrophones, SubmitEndsTheAudioWhileOneChannelIsAhead) {
  this->start_pipeline();
  this->hear_audio(64);
  this->mic2_.capture(std::vector<uint8_t>(64, 1));
  this->run_loop();
  // Streaming holds this back until the other channel has audio too
  this->hear_audio(64);
  this->run_loop();
  ASSERT_EQ(this->connection_.audio_bytes, 64);

  this->va_.request_submit();
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_bytes, 64);
  EXPECT_EQ(this->connection_.audio2_bytes, 64);
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_EQ(this->aborts(), 0);
}

TEST_F(TwoMicrophones, RetriedSubmitSendsNoAudioTwice) {
  this->start_pipeline();
  this->hear_audio(64);
  this->mic2_.capture(std::vector<uint8_t>(64, 1));
  this->connection_.refuse_messages = true;
  this->va_.request_submit();
  this->run_loop();
  this->connection_.refuse_messages = false;
  this->run_loop();
  EXPECT_EQ(this->connection_.audio_bytes, 64);
  EXPECT_EQ(this->connection_.audio2_bytes, 64);
  EXPECT_EQ(this->connection_.audio_ends, 1);
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_FALSE(this->mic2_.is_running());
}

TEST_F(TwoMicrophones, SubmitOnAStalledChannelAbortsTheRun) {
  this->start_pipeline();
  this->hear_audio(64);
  // The stall is measured in loop time, which the scheduler moves when it runs a timeout
  App.scheduler.set_timeout(&this->va_, TEST_TIMEOUT_ID, 0, [this]() { this->va_.call(); });
  this->run_loop();
  delay(AUDIO_CHANNEL_STALL_TIMEOUT_MS + 100);
  App.scheduler.set_timeout(&this->va_, TEST_TIMEOUT_ID, 0, [this]() { this->va_.request_submit(); });
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
  EXPECT_EQ(this->connection_.audio_ends, 0);
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, NewSubscriberReplacesAStaleOne) {
  // Home Assistant reconnects while its old connection has not timed out yet
  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_EQ(this->va_.get_api_connection(), &reconnected);

  this->va_.request_start(false, true);
  this->run_loop();
  EXPECT_EQ(reconnected.requests.size(), 1);
  EXPECT_EQ(this->pipelines(), 0);

  // Only the current client can unsubscribe
  this->va_.client_subscription(&this->connection_, false);
  EXPECT_EQ(this->va_.get_api_connection(), &reconnected);
}

TEST_F(VoiceAssistantStateMachine, NewSubscriberEndsTheRunOfTheStaleOne) {
  this->start_pipeline();
  this->hear_command();
  ASSERT_TRUE(this->va_.is_running());

  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
  // The new client gets no audio of a pipeline that it did not start
  EXPECT_FALSE(this->streams_microphone(reconnected));

  this->va_.request_start(false, true);
  this->run_loop();
  EXPECT_EQ(this->pipelines(reconnected), 1);
}

TEST_F(VoiceAssistantStateMachine, NewSubscriberAfterTheEndOfSpeechCanStartAPipeline) {
  this->start_pipeline();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_START);
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_START);
  // The microphone is still stopping and the device waits for the response of the old client
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_STT_VAD_END);

  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());

  this->va_.request_start(false, true);
  this->run_loop();
  EXPECT_EQ(this->pipelines(reconnected), 1);
}

TEST_F(VoiceAssistantStateMachine, ContinuousStartFromOnClientConnectedResumesListening) {
  api::VoiceAssistantTestConnection reconnected;
  this->va_.add_on_event_callback([this](TriggerEvent event) {
    if (event == TriggerEvent::VOICE_ASSISTANT_EVENT_CLIENT_CONNECTED)
      this->va_.request_start(true, true);
  });
  this->start_pipeline(true);
  ASSERT_TRUE(this->mic_.is_running());
  this->events_.clear();

  this->va_.client_subscription(&reconnected, true);
  // on_client_connected waits until the old pipeline has shut down
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_CLIENT_CONNECTED), 0);
  this->run_loop();
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_CLIENT_CONNECTED), 1);
  EXPECT_EQ(this->pipelines(reconnected), 1);
  EXPECT_TRUE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, NewSubscriberStopsTheResponseOfTheStaleOne) {
  this->start_pipeline();
  this->respond(false);
  this->start_playback();
  ASSERT_EQ(this->player_.stops, 0);

  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_EQ(this->player_.stops, 1);
  EXPECT_FALSE(this->va_.is_running());
  this->finish_playback();
  EXPECT_EQ(reconnected.announcements_finished, 0);
}

TEST_F(VoiceAssistantStateMachine, ResponseQueuedBeforeAReplacementIsNotPlayed) {
  this->start_pipeline();
  this->hear_command();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
              {{"conversation_id", "abc"}, {"continue_conversation", "0"}});
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_START, {{"text", "Done"}});
  // The old client's response arrives in the same batch as the new subscription
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_END, {{"url", "http://tts/response"}});
  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_TRUE(this->player_.urls.empty());
  EXPECT_EQ(this->text_fired(TriggerEvent::VOICE_ASSISTANT_EVENT_TTS_END), 0);

  this->wait_for_playback_start_timeout();
  EXPECT_EQ(reconnected.announcements_finished, 0);
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, UnsubscribeAndNewSubscriberInOnePassEndsTheOldRun) {
  this->start_pipeline();
  ASSERT_TRUE(this->mic_.is_running());
  this->events_.clear();

  // The old client leaves cleanly and a new one subscribes before loop() runs
  this->va_.client_subscription(&this->connection_, false);
  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_CLIENT_CONNECTED), 1);
  EXPECT_FALSE(this->streams_microphone(reconnected));

  this->va_.request_start(false, true);
  this->run_loop();
  EXPECT_EQ(this->pipelines(reconnected), 1);
}

TEST_F(VoiceAssistantStateMachine, ResponseTextQueuedBeforeAReplacementIsNotShown) {
  this->start_pipeline();
  this->hear_command();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
              {{"conversation_id", "abc"}, {"continue_conversation", "0"}});
  // The old client's response text arrives in the same batch as the new subscription
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_TTS_START, {{"text", "Done"}});
  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_EQ(this->text_fired(TriggerEvent::VOICE_ASSISTANT_EVENT_TTS_START), 0);
}

TEST_F(VoiceAssistantStateMachine, EventsQueuedBeforeAReplacementDoNotFire) {
  this->start_pipeline();
  this->hear_command();
  // The old client's last events arrive in the same batch as the new subscription
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
             {{"conversation_id", "abc"}, {"continue_conversation", "0"}});
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_INTENT_END), 0);
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_END), 0);
}

TEST_F(VoiceAssistantStateMachine, EventsQueuedBeforeTheSameClientSubscribesAgainDoNotFire) {
  this->start_pipeline();
  this->hear_command();
  // The client's last events arrive in the same batch as its unsubscribe and new subscription
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
             {{"conversation_id", "abc"}, {"continue_conversation", "0"}});
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  this->va_.client_subscription(&this->connection_, false);
  this->va_.client_subscription(&this->connection_, true);
  this->run_loop();
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_INTENT_END), 0);
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_END), 0);
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_CLIENT_CONNECTED), 2);
}

TEST_F(VoiceAssistantStateMachine, ContinuousRunBetweenPipelinesIsNotRestartedForANewClient) {
  this->start_pipeline(true);
  this->hear_command();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_INTENT_END,
              {{"conversation_id", "abc"}, {"continue_conversation", "0"}});
  // The run ends and the new client subscribes before the loop starts the next pipeline
  this->send(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_TRUE(reconnected.requests.empty());
  EXPECT_FALSE(this->va_.is_running());
}

TEST_F(VoiceAssistantStateMachine, RepeatedSubscriptionKeepsTheRun) {
  this->start_pipeline();
  this->va_.client_subscription(&this->connection_, true);
  this->run_loop();
  EXPECT_TRUE(this->va_.is_running());
  EXPECT_TRUE(this->streams_microphone());
  EXPECT_EQ(this->va_.get_api_connection(), &this->connection_);
}

class StopWhileTheMicrophoneStarts : public VoiceAssistantStateMachine, public ::testing::WithParamInterface<bool> {};

TEST_P(StopWhileTheMicrophoneStarts, StopsBothSources) {
  microphone::VoiceAssistantTestMicrophoneSource mic2;
  this->va_.set_microphone_source2(&mic2);
  // Only one source still starting is enough to keep the assistant in STARTING_MICROPHONE
  (GetParam() ? mic2 : this->mic_).set_microphone_up(false);
  this->va_.request_start(false, true);
  this->run_loop();
  ASSERT_TRUE(this->mic_.is_enabled());
  ASSERT_TRUE(mic2.is_enabled());

  this->va_.request_stop();
  this->run_loop();
  this->mic_.set_microphone_up(true);
  mic2.set_microphone_up(true);
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_FALSE(mic2.is_running());
}

INSTANTIATE_TEST_SUITE_P(VoiceAssistantStateMachine, StopWhileTheMicrophoneStarts, ::testing::Bool());

TEST_F(VoiceAssistantStateMachine, RefusedStopRequestIsSentAgain) {
  this->start_pipeline();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_START);
  this->connection_.reject_stop = true;
  this->va_.request_stop();
  this->run_loop();
  EXPECT_FALSE(this->va_.is_running());
  ASSERT_EQ(this->aborts(), 0);

  this->connection_.reject_stop = false;
  this->run_loop();
  EXPECT_EQ(this->aborts(), 1);
}

TEST_F(VoiceAssistantStateMachine, RefusedStopRequestDoesNotEndTheNextPipeline) {
  this->start_pipeline();
  this->connection_.reject_stop = true;
  this->va_.request_stop();
  this->run_loop();

  // The start request replaces the run that the stop was for
  this->start_pipeline();
  this->connection_.reject_stop = false;
  this->run_loop();
  EXPECT_EQ(this->pipelines(), 2);
  EXPECT_EQ(this->aborts(), 0);
  EXPECT_TRUE(this->streams_microphone());
}

TEST_F(VoiceAssistantStateMachine, RefusedStopRequestDoesNotBlockTheStartRequest) {
  this->start_pipeline();
  this->connection_.reject_stop = true;
  this->va_.request_stop();
  this->run_loop();

  // Two loops start the microphone, the third one sends the start request
  this->va_.request_start(false, true);
  this->va_.call();
  this->va_.call();
  ASSERT_EQ(this->pipelines(), 1);
  this->connection_.reject_stop = false;
  this->connection_.stop_fills_buffer = true;
  this->va_.call();
  EXPECT_EQ(this->pipelines(), 2);
  EXPECT_EQ(this->aborts(), 0);
}

TEST_F(VoiceAssistantStateMachine, RefusedStopRequestIsSentAfterARefusedStartRequest) {
  this->start_pipeline();
  this->connection_.reject_stop = true;
  this->va_.request_stop();
  this->run_loop();

  this->connection_.reject_start = true;
  this->va_.request_start(false, true);
  this->run_loop();
  this->connection_.reject_stop = false;
  this->run_loop();
  EXPECT_EQ(this->pipelines(), 1);
  EXPECT_EQ(this->aborts(), 1);
}

TEST_F(VoiceAssistantStateMachine, RefusedStopRequestIsNotSentToANewClient) {
  this->start_pipeline();
  this->connection_.reject_stop = true;
  this->va_.request_stop();
  this->run_loop();

  api::VoiceAssistantTestConnection reconnected;
  this->va_.client_subscription(&reconnected, true);
  this->run_loop();
  EXPECT_TRUE(reconnected.requests.empty());
  this->va_.client_subscription(&reconnected, false);
}

TEST_F(VoiceAssistantStateMachine, RunEndWithoutRunStartEndsThePipeline) {
  // Home Assistant answers like this while its setup wizard waits for the wake word
  this->start_pipeline();
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_RUN_END);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_END), 1);
}

TEST_F(VoiceAssistantStateMachine, IdleDeviceIgnoresTheSpeechEventsOfAnOpenRun) {
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_START);
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_VAD_START);
  this->event(VoiceAssistantEvent::VOICE_ASSISTANT_STT_VAD_END);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_LISTENING), 0);
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_STT_VAD_START), 0);
  EXPECT_EQ(this->fired(TriggerEvent::VOICE_ASSISTANT_EVENT_STT_VAD_END), 0);
}

TEST_F(VoiceAssistantStateMachine, RejectedStartRequestStopsTheMicrophone) {
  this->connection_.reject_start = true;
  this->va_.request_start(false, false);
  this->run_loop();
  EXPECT_EQ(this->pipelines(), 0);
  EXPECT_FALSE(this->va_.is_running());
  EXPECT_FALSE(this->mic_.is_running());
}

}  // namespace esphome::voice_assistant::testing
#endif  // USE_HOST
