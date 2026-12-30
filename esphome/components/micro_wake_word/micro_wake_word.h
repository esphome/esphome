#pragma once

#ifdef USE_ESP32

#include "preprocessor_settings.h"
#include "streaming_model.h"
#ifdef USE_MICRO_WAKE_WORD_PLAYBACK
#include "playback_detection.h"
#endif

#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/ring_buffer/ring_buffer.h"

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"

#ifdef USE_OTA_STATE_LISTENER
#include "esphome/components/ota/ota_backend.h"
#endif

#include <freertos/event_groups.h>

#include <algorithm>
#include <atomic>

#include <frontend.h>
#include <frontend_util.h>

namespace esphome::micro_wake_word {

static constexpr uint16_t DEFAULT_RING_BUFFER_DURATION_MS = 120;

#ifdef USE_MICRO_WAKE_WORD_PLAYBACK
static constexpr uint32_t AUDIO_SAMPLE_RATE = 16000;
// 10 ms of audio
static constexpr size_t PLAYBACK_BLOCK_FRAMES = AUDIO_SAMPLE_RATE / 100;
// Duration of 16 kHz samples. Exact, and avoids a 64-bit division.
static constexpr int64_t samples_to_us(int64_t samples) { return samples * 125 / 2; }
#endif

enum State {
  STARTING,
  DETECTING_WAKE_WORD,
  STOPPING,
  STOPPED,
};

class MicroWakeWord final : public Component
#ifdef USE_OTA_STATE_LISTENER
    ,
                            public ota::OTAGlobalStateListener
#endif
{
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override;
  void dump_config() override;

#ifdef USE_OTA_STATE_LISTENER
  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *comp) override;
#endif

#ifdef USE_MICRO_WAKE_WORD_PLAYBACK
  void set_playback_rejection(microphone::MicrophoneSource *source, uint32_t window_ms) {
    this->playback_source_ = source;
    this->playback_window_ms_ = window_ms;
  }
  void add_playback_target(WakeWordModel *model, WakeWordModel *reference) {
    this->playback_targets_.push_back({model, reference});
  }
#endif
  void start();
  void stop();

  bool is_running() const { return this->state_ != State::STOPPED; }

  void set_features_step_size(uint8_t step_size) { this->features_step_size_ = step_size; }

  void set_ring_buffer_duration_ms(uint16_t duration_ms) { this->ring_buffer_duration_ms_ = duration_ms; }

  void set_microphone_source(microphone::MicrophoneSource *microphone_source) {
    this->microphone_source_ = microphone_source;
  }

  void set_stop_after_detection(bool stop_after_detection) { this->stop_after_detection_ = stop_after_detection; }

  void set_task_stack_in_psram(bool task_stack_in_psram) { this->task_stack_in_psram_ = task_stack_in_psram; }

#ifdef USE_MICRO_WAKE_WORD_DETECTED_TRIGGER
  /// Sets the on_wake_word_detected automation, run after the callbacks
  void set_on_wake_word_detected(void (*callback)(const DetectionEvent &)) { this->on_wake_word_detected_ = callback; }
#endif

  /// The event's string pointers are only valid during the call.
  template<typename F> void add_on_wake_word_detected_callback(F &&callback) {
    this->wake_word_detected_callback_.add(std::forward<F>(callback));
  }

  void add_wake_word_model(WakeWordModel *model);

  /// @brief Adds a runtime-downloaded wake word model. Must be called from the main loop.
  /// If the inference task is running it is paused at a safe point before the model lists are mutated,
  /// so the task never observes a half-updated vector.
  /// Callers should check get_model_by_id() before constructing the model: a WakeWordModel permanently
  /// claims a preference backend that is not released when the model is destroyed, so building one only to
  /// have it rejected here costs internal RAM that never comes back.
  /// @return True if the model was added, false if it has no valid data, on a duplicate id, or if the task
  /// could not be paused
  bool add_runtime_model(std::unique_ptr<WakeWordModel> model);

  /// @brief Removes a runtime-downloaded wake word model and frees its interpreter, arenas, and model buffer.
  /// Must be called from the main loop. If the inference task is running it is paused at a safe point first,
  /// and any queued detection events are dropped (they hold pointers into the model being destroyed).
  /// @return True if the model was removed, false if the id is not a runtime model or the task could not be paused
  bool remove_runtime_model(const std::string &model_id);

  /// @brief Returns the wake word model with the given id, or nullptr if none matches (compiled or runtime).
  /// Must be called from the main loop, as the returned pointer is invalidated by remove_runtime_model().
  WakeWordModel *get_model_by_id(const std::string &model_id);

  /// @brief Returns the ids of all runtime-downloaded models. Must be called from the main loop.
  std::vector<std::string> get_runtime_model_ids();

  /// @brief Returns the feature step size (ms) the frontend is configured for. Runtime models must match it.
  uint8_t get_features_step_size() const { return this->features_step_size_; }

#ifdef USE_MICRO_WAKE_WORD_VAD
  void add_vad_model(const uint8_t *model_start, size_t model_size, uint8_t probability_cutoff,
                     size_t sliding_window_size, size_t tensor_arena_size);

  // Intended for the voice assistant component to fetch VAD status
  bool get_vad_state() { return this->vad_state_; }

  void set_vad_enabled(bool enabled) {
    if (enabled) {
      this->vad_model_->enable();
    } else {
      this->vad_model_->disable();
    }
  }
#endif

  // Intended for the voice assistant component to access which wake words are available
  // Since these are pointers to the WakeWordModel objects, the voice assistant component can enable or disable them
  std::vector<WakeWordModel *> get_wake_words();

 protected:
  microphone::MicrophoneSource *microphone_source_{nullptr};
#ifdef USE_MICRO_WAKE_WORD_DETECTED_TRIGGER
  void (*on_wake_word_detected_)(const DetectionEvent &){nullptr};
#endif
  LazyCallbackManager<void(const DetectionEvent &)> wake_word_detected_callback_;
  State state_{State::STOPPED};

  std::weak_ptr<ring_buffer::RingBuffer> ring_buffer_;
  std::vector<WakeWordModel *> wake_word_models_;
  std::vector<std::unique_ptr<WakeWordModel>> runtime_models_;

#ifdef USE_MICRO_WAKE_WORD_VAD
  std::unique_ptr<VADModel> vad_model_;
  bool vad_state_{false};
#endif

  // The last start() or stop() request; loop() moves the state toward it
  bool want_running_{false};

  bool stop_after_detection_;

  bool task_stack_in_psram_{false};

  uint8_t features_step_size_;
  uint16_t ring_buffer_duration_ms_{DEFAULT_RING_BUFFER_DURATION_MS};  // at most a second, see the schema

  // Only the inference task uses this buffer, for the microphone and then for the playback. It saves stack in that
  // task.
  int8_t features_buffer_[PREPROCESSOR_FEATURE_SIZE];

  // Audio frontend handles generating spectrogram features
  struct FrontendConfig frontend_config_;
  struct FrontendState frontend_state_;

  // Handles managing the stop/state of the inference task
  EventGroupHandle_t event_group_;

  // Used to send messages about the models' states to the main loop
  QueueHandle_t detection_queue_;

  StaticTask inference_task_;
#ifdef USE_MICRO_WAKE_WORD_PLAYBACK
  struct PlaybackBlock {
    int16_t samples[PLAYBACK_BLOCK_FRAMES];
    uint32_t time_ms;
    uint32_t sequence;
  };
  void receive_playback_(const microphone::AudioCapture &capture);
  void process_playback_(uint32_t microphone_ms);
  void stop_playback_();
  bool playback_enabled_() const {
    return this->playback_queue_ != nullptr &&
           std::any_of(this->playback_targets_.begin(), this->playback_targets_.end(),
                       [](const PlaybackTarget &target) { return target.is_enabled(); });
  }
  bool playback_running_() const {
    return std::any_of(this->playback_targets_.begin(), this->playback_targets_.end(),
                       [](const PlaybackTarget &target) { return target.is_running(); });
  }
  Mutex capture_mutex_;
  int64_t microphone_end_us_{};
  uint32_t microphone_ms_{};
  microphone::MicrophoneSource *playback_source_{};
  StaticVector<PlaybackTarget, MICRO_WAKE_WORD_PLAYBACK_TARGET_COUNT> playback_targets_;
  static constexpr size_t PLAYBACK_QUEUE_LENGTH = 8;
  RAMUniquePtr<uint8_t[]> playback_storage_;
  StaticQueue_t playback_queue_buffer_;
  QueueHandle_t playback_queue_{};
  FrontendState playback_frontend_{};
  // Only the reference microphone callback writes the partial block.
  PlaybackBlock playback_block_{};
  size_t playback_fill_{};
  // Only the inference task uses this block. It is too large for the stack of that task.
  PlaybackBlock inference_block_{};
  int64_t next_capture_us_{};
  uint32_t next_sequence_{};
  uint32_t playback_window_ms_{};
  // The references have checked the playback up to this time.
  uint32_t playback_checked_ms_{};
  // End of the newest reference block received, queued or skipped as silence.
  std::atomic<uint32_t> playback_received_ms_{};
  std::atomic<uint32_t> playback_dropped_{};
  uint8_t silent_blocks_{};
#endif

  static void inference_task(void *params);

  /// @brief Suspends the inference task
  void suspend_task_();
  /// @brief Resumes the inference task
  void resume_task_();

  /// @brief Parks the inference task at a safe point (or verifies it isn't running) so the model lists may be
  /// mutated from the main loop. Every successful call must be paired with unlock_models_().
  /// @return True if the lists may be mutated, false if the running task never acknowledged the pause request
  bool try_lock_models_();
  /// @brief Releases the inference task parked by a successful try_lock_models_() call
  void unlock_models_();

  void set_state_(State state);

  /// @brief Generates a spectrogram feature from an input buffer of audio samples. The frontend buffers samples
  /// internally, so callers may stream arbitrary-sized chunks; a feature is only emitted once enough samples have
  /// accumulated to fill a full analysis window.
  /// @param audio_buffer (const int16_t *) Buffer containing input audio samples
  /// @param samples_available (size_t) Number of samples available in the input buffer
  /// @param features_buffer (int8_t *) Buffer to store the generated feature, valid only when the return value is true
  /// @param processed_samples (size_t *) Set to the number of samples consumed from the input buffer
  /// @return True if a new feature was generated; false if more samples are required
  bool generate_features_(FrontendState &frontend, const int16_t *audio_buffer, size_t samples_available,
                          int8_t features_buffer[PREPROCESSOR_FEATURE_SIZE], size_t *processed_samples);

  /// @brief Processes any new probabilities for each model. If any wake word is detected, it will send a DetectionEvent
  /// to the detection_queue_.
  void process_probabilities_();

  /// @brief Deletes each model's TFLite interpreters and frees tensor arena memory.
  void unload_models_();

  /// @brief Runs an inference with each model using the new spectrogram features
  /// @param audio_features (int8_t *) Buffer containing new spectrogram features
  /// @return True if successful, false if any errors were encountered
  bool update_model_probabilities_(const int8_t audio_features[PREPROCESSOR_FEATURE_SIZE]);
};

}  // namespace esphome::micro_wake_word

#endif  // USE_ESP32
