#pragma once

#include "esphome/core/defines.h"

#ifdef USE_VOICE_ASSISTANT

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "esphome/components/api/api_connection.h"
#include "esphome/components/audio/audio_transfer_buffer.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/microphone/microphone_source.h"
#ifdef USE_MEDIA_PLAYER
#include "esphome/components/media_player/media_player.h"
#endif
#ifdef USE_MICRO_WAKE_WORD
#include "esphome/components/micro_wake_word/micro_wake_word.h"
#endif
#ifdef USE_SPEAKER
#include "esphome/components/speaker/speaker.h"
#endif
#include "esphome/components/socket/socket.h"

#include <span>
#include <vector>

namespace esphome::voice_assistant {

// Version 1: Initial version
// Version 2: Adds raw speaker support
static const uint32_t LEGACY_INITIAL_VERSION = 1;
static const uint32_t LEGACY_SPEAKER_SUPPORT = 2;

enum VoiceAssistantFeature : uint32_t {
  FEATURE_VOICE_ASSISTANT = 1 << 0,
  FEATURE_SPEAKER = 1 << 1,
  FEATURE_API_AUDIO = 1 << 2,
  FEATURE_TIMERS = 1 << 3,
  FEATURE_ANNOUNCE = 1 << 4,
  FEATURE_START_CONVERSATION = 1 << 5,
  FEATURE_MULTI_CHANNEL_AUDIO = 1 << 6,
  FEATURE_WAKE_WORD_AUDIO = 1 << 7,
  FEATURE_LIVE_SESSION = 1 << 8,
};

enum class State : uint8_t {
  IDLE,
  START_MICROPHONE,
  STARTING_MICROPHONE,
  WAIT_FOR_VAD,
  WAITING_FOR_VAD,
  START_PIPELINE,
  STARTING_PIPELINE,
  STREAMING_MICROPHONE,
  STOP_MICROPHONE,
  STOPPING_MICROPHONE,
  AWAITING_RESPONSE,
  STREAMING_RESPONSE,
  RESPONSE_FINISHED,
};

enum class VoiceAssistantEvent : uint8_t {
  VOICE_ASSISTANT_EVENT_LISTENING,
  VOICE_ASSISTANT_EVENT_START,
  VOICE_ASSISTANT_EVENT_WAKE_WORD_DETECTED,
  VOICE_ASSISTANT_EVENT_WAKE_WORD_REJECTED,
  VOICE_ASSISTANT_EVENT_END,
  VOICE_ASSISTANT_EVENT_IDLE,
  VOICE_ASSISTANT_EVENT_CLIENT_CONNECTED,
  VOICE_ASSISTANT_EVENT_CLIENT_DISCONNECTED,
  VOICE_ASSISTANT_EVENT_INTENT_START,
  VOICE_ASSISTANT_EVENT_INTENT_END,
  VOICE_ASSISTANT_EVENT_STT_VAD_START,
  VOICE_ASSISTANT_EVENT_STT_VAD_END,
  VOICE_ASSISTANT_EVENT_TTS_STREAM_START,
  VOICE_ASSISTANT_EVENT_TTS_STREAM_END,
  // Events with a text
  VOICE_ASSISTANT_EVENT_STT_END,
  VOICE_ASSISTANT_EVENT_TTS_START,
  VOICE_ASSISTANT_EVENT_TTS_END,
  VOICE_ASSISTANT_EVENT_INTENT_PROGRESS,
  // Timer events
  VOICE_ASSISTANT_EVENT_TIMER_STARTED,
  VOICE_ASSISTANT_EVENT_TIMER_UPDATED,
  VOICE_ASSISTANT_EVENT_TIMER_CANCELLED,
  VOICE_ASSISTANT_EVENT_TIMER_FINISHED,
};

enum AudioMode : uint8_t {
  AUDIO_MODE_UDP,
  AUDIO_MODE_API,
};

struct Timer {
  std::string id;
  std::string name;
  uint32_t total_seconds;
  uint32_t seconds_left;
  bool is_active;

  /// Buffer size for to_str() - sufficient for typical timer names
  static constexpr size_t TO_STR_BUFFER_SIZE = 128;
  /// Format to buffer, returns pointer to buffer (may truncate long names)
  const char *to_str(std::span<char, TO_STR_BUFFER_SIZE> buffer) const {
    snprintf(buffer.data(), buffer.size(),
             "Timer(id=%s, name=%s, total_seconds=%" PRIu32 ", seconds_left=%" PRIu32 ", is_active=%s)",
             this->id.c_str(), this->name.c_str(), this->total_seconds, this->seconds_left, YESNO(this->is_active));
    return buffer.data();
  }
};

struct WakeWord {
  std::string id;
  std::string wake_word;
  std::vector<std::string> trained_languages;
};

#ifdef USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
struct WakeWordDetection {
  std::string id;
  float probability;
  float probability_cutoff;
  // 0 once used
  uint32_t detected_at{0};
};
#endif

struct Configuration {
  std::vector<WakeWord> available_wake_words;
  std::vector<std::string> active_wake_words;
  uint32_t max_active_wake_words;
};

#ifdef USE_MEDIA_PLAYER
enum class MediaPlayerResponseState : uint8_t {
  IDLE,
  URL_SENT,
  PLAYING,
  FINISHED,
};
#endif

class VoiceAssistant final : public Component {
 public:
  VoiceAssistant();

  void loop() override;
  void setup() override;
  float get_setup_priority() const override;
  void start_streaming();
  void start_streaming(struct sockaddr_storage *addr, uint16_t port);
  void failed_to_start();

  void set_microphone_source(microphone::MicrophoneSource *mic_source) { this->mic_source_ = mic_source; }
  void set_microphone_source2(microphone::MicrophoneSource *mic_source2) { this->mic_source2_ = mic_source2; }
#ifdef USE_MICRO_WAKE_WORD
  void set_micro_wake_word(micro_wake_word::MicroWakeWord *mww) { this->micro_wake_word_ = mww; }
#endif
#ifdef USE_SPEAKER
  void set_speaker(speaker::Speaker *speaker) {
    this->speaker_ = speaker;
    this->local_output_ = true;
  }
#endif
#ifdef USE_MEDIA_PLAYER
  void set_media_player(media_player::MediaPlayer *media_player) {
    this->media_player_ = media_player;
    this->local_output_ = true;
  }
#endif

  uint32_t get_legacy_version() const {
#ifdef USE_SPEAKER
    if (this->speaker_ != nullptr) {
      return LEGACY_SPEAKER_SUPPORT;
    }
#endif
    return LEGACY_INITIAL_VERSION;
  }

  uint32_t get_feature_flags() const {
    uint32_t flags = 0;
    flags |= VoiceAssistantFeature::FEATURE_VOICE_ASSISTANT;
    flags |= VoiceAssistantFeature::FEATURE_API_AUDIO;
    if (this->mic_source2_ != nullptr) {
      flags |= VoiceAssistantFeature::FEATURE_MULTI_CHANNEL_AUDIO;
    }
#ifdef USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
    flags |= VoiceAssistantFeature::FEATURE_WAKE_WORD_AUDIO;
#endif
#ifdef USE_SPEAKER
    if (this->speaker_ != nullptr) {
      flags |= VoiceAssistantFeature::FEATURE_SPEAKER;
    }
#endif

    if (this->has_timers_) {
      flags |= VoiceAssistantFeature::FEATURE_TIMERS;
    }

#ifdef USE_MEDIA_PLAYER
    if (this->media_player_ != nullptr) {
      flags |= VoiceAssistantFeature::FEATURE_ANNOUNCE;
      flags |= VoiceAssistantFeature::FEATURE_START_CONVERSATION;
    }
#endif
#ifdef USE_VOICE_ASSISTANT_LIVE_SESSION
    flags |= VoiceAssistantFeature::FEATURE_LIVE_SESSION;
#endif

    return flags;
  }

  void request_start(bool continuous, bool silence_detection);
  void request_stop();

  void on_event(const api::VoiceAssistantEventResponse &msg);
  void on_audio(const api::VoiceAssistantAudio &msg);
  void on_timer_event(const api::VoiceAssistantTimerEventResponse &msg);
  void on_announce(const api::VoiceAssistantAnnounceRequest &msg);
  void on_set_configuration(const std::vector<std::string> &active_wake_words);
  const Configuration &get_configuration();

  bool is_running() const { return this->state_ != State::IDLE; }
  void set_continuous(bool continuous) { this->continuous_ = continuous; }
  bool is_continuous() const { return this->continuous_; }
  /// The voice_assistant.is_running condition: a pipeline is running or continuous mode keeps one coming.
  bool is_running_or_continuous() const { return this->is_running() || this->is_continuous(); }

  void set_use_wake_word(bool use_wake_word) { this->use_wake_word_ = use_wake_word; }

  /// The pipeline is a live session: the microphone stays open while the device plays the audio of the session.
  bool is_live_session() const {
#ifdef USE_VOICE_ASSISTANT_LIVE_SESSION
    return this->live_session_;
#else
    return false;
#endif
  }

#ifdef USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
  void set_wake_word_audio(uint32_t buffer_duration_ms, uint32_t timeout_ms) {
    this->wake_word_audio_buffer_duration_ = buffer_duration_ms;
    this->wake_word_audio_timeout_ = timeout_ms;
  }
#endif
  bool is_wake_word_audio_active() const {
#ifdef USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
    return this->wake_word_audio_requested_ && (this->api_client_ != nullptr);
#else
    return false;
#endif
  }

  void set_noise_suppression_level(uint8_t noise_suppression_level) {
    this->noise_suppression_level_ = noise_suppression_level;
  }
  void set_auto_gain(uint8_t auto_gain) { this->auto_gain_ = auto_gain; }
  void set_volume_multiplier(float volume_multiplier) { this->volume_multiplier_ = volume_multiplier; }
  void set_conversation_timeout(uint32_t conversation_timeout) { this->conversation_timeout_ = conversation_timeout; }
  void set_tts_playback_start_timeout(uint32_t timeout) { this->tts_playback_start_timeout_ = timeout; }
  void reset_conversation_id();

#ifdef USE_VOICE_ASSISTANT_EVENT_CALLBACK
  /// Events that carry no data
  template<typename F> void add_on_event_callback(F &&callback) {
    this->event_callback_.add(std::forward<F>(callback));
  }
#endif
#ifdef USE_VOICE_ASSISTANT_TEXT_EVENT_CALLBACK
  /// Events that carry a text: STT result, TTS text or URL, intent progress URL
  template<typename F> void add_on_text_event_callback(F &&callback) {
    this->text_event_callback_.add(std::forward<F>(callback));
  }
#endif
#ifdef USE_VOICE_ASSISTANT_ERROR_CALLBACK
  /// Errors with code and message
  template<typename F> void add_on_error_callback(F &&callback) {
    this->error_callback_.add(std::forward<F>(callback));
  }
#endif

  void client_subscription(api::APIConnection *client, bool subscribe, uint32_t flags = 0);
  api::APIConnection *get_api_connection() const { return this->api_client_; }

  void set_wake_word(const std::string &wake_word) { this->wake_word_ = wake_word; }

#ifdef USE_VOICE_ASSISTANT_TIMER_EVENT_CALLBACK
  /// Timer started, updated, cancelled or finished
  template<typename F> void add_on_timer_event_callback(F &&callback) {
    this->timer_event_callback_.add(std::forward<F>(callback));
  }
#endif
#ifdef USE_VOICE_ASSISTANT_TIMER_TICK_CALLBACK
  /// All timers, once a second while any timer exists
  template<typename F> void add_on_timer_tick_callback(F &&callback) {
    this->timer_tick_callback_.add(std::forward<F>(callback));
  }
#endif
  void set_has_timers(bool has_timers) { this->has_timers_ = has_timers; }
  const std::vector<Timer> &get_timers() const { return this->timers_; }

 protected:
  bool allocate_buffers_();
  void clear_buffers_(bool clear_microphone_audio = true);
  void deallocate_buffers_();
  size_t ring_buffer_size_() const;

#ifdef USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
  void update_wake_word_audio_();
  void clear_wake_word_verdict_();
  void end_wake_word_audio_stream_();
#endif

  void set_state_(State state);
  void set_state_(State state, State desired_state);
  /// Move to state, or only make it the desired state while the microphone is still stopping
  void set_state_after_mic_stop_(State state);
  /// Fire on_end once for the requested pipeline
  void end_session_();
  // Each runs the automations of its group; empty when no automation uses that group
  void fire_event_(VoiceAssistantEvent event) {
#ifdef USE_VOICE_ASSISTANT_EVENT_CALLBACK
    this->event_callback_.call(event);
#endif
  }
  /// Whether the client that queued a deferred event is still the subscribed one
  bool is_current_client_(uint8_t generation) const {
    return (this->api_client_ != nullptr) && (generation == this->client_generation_);
  }
  void defer_event_(VoiceAssistantEvent event) {
#ifdef USE_VOICE_ASSISTANT_EVENT_CALLBACK
    this->defer([this, event, generation = this->client_generation_]() {
      if (this->is_current_client_(generation))
        this->event_callback_.call(event);
    });
#endif
  }
  void fire_text_event_(VoiceAssistantEvent event, const std::string &text) {
#ifdef USE_VOICE_ASSISTANT_TEXT_EVENT_CALLBACK
    this->text_event_callback_.call(event, text);
#endif
  }
  void defer_text_event_(VoiceAssistantEvent event, std::string text) {
#ifdef USE_VOICE_ASSISTANT_TEXT_EVENT_CALLBACK
    this->defer([this, event, text = std::move(text), generation = this->client_generation_]() {
      if (this->is_current_client_(generation))
        this->text_event_callback_.call(event, text);
    });
#endif
  }
  void defer_error_(std::string code, std::string message) {
#ifdef USE_VOICE_ASSISTANT_ERROR_CALLBACK
    this->defer([this, code = std::move(code), message = std::move(message), generation = this->client_generation_]() {
      if (this->is_current_client_(generation))
        this->error_callback_.call(code, message);
    });
#endif
  }
  // Literals: this plus two pointers fits the scheduler's inline storage, no heap box
  void defer_error_(const char *code, const char *message) {
#ifdef USE_VOICE_ASSISTANT_ERROR_CALLBACK
    this->defer([this, code, message]() { this->error_callback_.call(code, message); });
#endif
  }
  void fire_error_(const char *code, const char *message) {
#ifdef USE_VOICE_ASSISTANT_ERROR_CALLBACK
    this->error_callback_.call(code, message);
#endif
  }
  void fire_timer_event_(VoiceAssistantEvent event, const Timer &timer) {
#ifdef USE_VOICE_ASSISTANT_TIMER_EVENT_CALLBACK
    this->timer_event_callback_.call(event, timer);
#endif
  }
  /// Mark Home Assistant's run as over and drop the RUN_END fallback timer
  void end_run_();
  /// Return to idle after the client of the current pipeline is gone, also from a microphone shutdown that is
  /// already running
  void stop_pipeline_without_client_();
  /// Stop what the previous client left running, its response included, before a new client gets the device
  void abandon_replaced_client_();
  /// Stop a playing or queued response and tell Home Assistant when the TTS stream is still open
  void cancel_response_();
#ifdef USE_VOICE_ASSISTANT_LIVE_SESSION
  /// Play the audio stream of the live session
  void start_live_playback_();
  /// Stop the audio stream of the live session, if it still plays
  void end_live_session_();
#endif
  bool start_udp_socket_();
  void signal_stop_();
  void start_playback_timeout_(uint32_t timeout_ms);
#ifdef USE_MEDIA_PLAYER
  /// Track the response that the media player is about to get, from its start to its end
  void expect_media_player_response_();
#endif

  // Drains the exposed microphone audio and sends it to Home Assistant over the API in one loop() pass.
  void stream_api_audio_();
  // Handles a pass where at least one configured channel has no audio exposed, timing out a channel that
  // stalls. See audio_channel_stall_start_.
  void handle_channel_stall_(size_t available, size_t available2);

  std::unique_ptr<socket::Socket> socket_ = nullptr;
  struct sockaddr_storage dest_addr_;

#ifdef USE_VOICE_ASSISTANT_EVENT_CALLBACK
  CallbackManager<void(VoiceAssistantEvent)> event_callback_;
#endif
#ifdef USE_VOICE_ASSISTANT_TEXT_EVENT_CALLBACK
  CallbackManager<void(VoiceAssistantEvent, const std::string &)> text_event_callback_;
#endif
#ifdef USE_VOICE_ASSISTANT_ERROR_CALLBACK
  CallbackManager<void(const std::string &, const std::string &)> error_callback_;
#endif

  api::APIConnection *api_client_{nullptr};

  std::vector<Timer> timers_;
  void timer_tick_();
#ifdef USE_VOICE_ASSISTANT_TIMER_EVENT_CALLBACK
  CallbackManager<void(VoiceAssistantEvent, const Timer &)> timer_event_callback_;
#endif
#ifdef USE_VOICE_ASSISTANT_TIMER_TICK_CALLBACK
  CallbackManager<void(const std::vector<Timer> &)> timer_tick_callback_;
#endif

  microphone::MicrophoneSource *mic_source_{nullptr};
  microphone::MicrophoneSource *mic_source2_{nullptr};
#ifdef USE_SPEAKER
  void write_speaker_();
  speaker::Speaker *speaker_{nullptr};
  uint8_t *speaker_buffer_{nullptr};
  size_t speaker_buffer_index_{0};
  size_t speaker_buffer_size_{0};
  size_t speaker_bytes_received_{0};
#endif
#ifdef USE_MEDIA_PLAYER
  media_player::MediaPlayer *media_player_{nullptr};
  std::string tts_response_url_;
#endif

  std::string conversation_id_;

  std::string wake_word_;

  // Zero-copy sources that read directly from each microphone channel's ring buffer internal storage.
  // Each source owns its ring buffer; the matching ``ring_buffer_``/``ring_buffer2_`` weak_ptr is used by
  // the microphone callback (a different thread) to write into it.
  std::unique_ptr<audio::RingBufferAudioSource> audio_source_;
  std::unique_ptr<audio::RingBufferAudioSource> audio_source2_;
  std::weak_ptr<ring_buffer::RingBuffer> ring_buffer_;
  std::weak_ptr<ring_buffer::RingBuffer> ring_buffer2_;

  // When streaming multiple channels, the send loop holds an exposed chunk on one channel until the other
  // channel also has audio so the channels are always sent together (an empty payload looks like
  // end-of-stream to Home Assistant). Home Assistant has no stream timeout, so a channel that stops
  // producing entirely would hang streaming forever. This records when such an imbalance began so a
  // prolonged one can be detected and stopped; 0 means no imbalance is currently being timed.
  uint32_t audio_channel_stall_start_{0};

  float volume_multiplier_;
  uint32_t conversation_timeout_;
  // Keep in sync with TTS_PLAYBACK_START_TIMEOUT_DEFAULT in __init__.py.
  uint32_t tts_playback_start_timeout_{15000};

  Configuration config_{};

#ifdef USE_MICRO_WAKE_WORD
  micro_wake_word::MicroWakeWord *micro_wake_word_{nullptr};
#endif

#ifdef USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
  WakeWordDetection detection_{};
  uint32_t wake_word_audio_buffer_duration_{0};
  uint32_t wake_word_audio_timeout_{0};
#endif

  // 1 byte members grouped at the end so they share padding instead of each taking a word
  State state_{State::IDLE};
  State desired_state_{State::IDLE};
  AudioMode audio_mode_{AUDIO_MODE_UDP};
  bool has_timers_{false};
  bool timer_tick_running_{false};
#ifdef USE_SPEAKER
  bool wait_for_stream_end_{false};
  bool stream_ended_{false};
#endif
#ifdef USE_MEDIA_PLAYER
  MediaPlayerResponseState media_player_response_state_{MediaPlayerResponseState::IDLE};
  bool started_streaming_tts_{false};
#endif
  bool local_output_{false};
  bool use_wake_word_;
  uint8_t noise_suppression_level_;
  uint8_t auto_gain_;
  // Changes whenever api_client_ does, so a deferred event of an earlier subscription is dropped
  uint8_t client_generation_{0};
  bool continuous_{false};
  // A pipeline was requested and on_end has not fired for it yet
  bool end_pending_{false};
  // Set on RUN_START; cleared by RUN_END, the next start or an unsubscribe
  bool run_active_{false};
  // Set by each local start; a conversation that Home Assistant starts first uses the default
  bool silence_detection_{true};
  bool continue_conversation_{false};
  // A new client replaced a stale one; on_client_connected waits until the old pipeline is idle
  bool client_connected_pending_{false};
  bool udp_socket_running_{false};
#ifdef USE_VOICE_ASSISTANT_LIVE_SESSION
  bool live_session_{false};
  // on_start ran for the pipeline, so the audio of the session can follow the sounds that it plays
  bool live_start_triggered_{false};
#endif
#ifdef USE_VOICE_ASSISTANT_WAKE_WORD_AUDIO
  bool wake_word_audio_requested_{false};
  bool wake_word_audio_buffering_{false};
  bool start_with_detection_{false};
  bool streaming_before_response_{false};
  // The scheduler cannot tell if the verdict timeout is still set
  bool wake_word_verdict_pending_{false};
#endif
};

extern VoiceAssistant *global_voice_assistant;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::voice_assistant

#endif  // USE_VOICE_ASSISTANT
