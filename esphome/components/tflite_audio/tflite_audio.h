#pragma once

#include "esphome/core/defines.h"

// ESP_PLATFORM: host tests build the runtime define without having FreeRTOS or the audio frontend.
#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "audio_engine.h"
#include "detection_window.h"

#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#include "esphome/core/automation.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/core/string_ref.h"

#include <atomic>

namespace esphome::tflite_audio {

/// @brief One streaming wake word model, on top of the tflite_micro_runtime component.
/// The AudioEngine feeds it feature slices. The runtime owns the model, its tensor arena and the interpreter;
/// this class provides the resource variables a streaming model keeps its state in, and decides on a detection.
/// The main loop asks for listening and reports the outcome. Loading, inference and unloading happen on the
/// engine's task, which is the only one to touch the model while it listens.
class TFLiteAudio final : public tflite_micro_runtime::TFLiteMicroHelper {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  void start();
  void stop() { this->wanted_ = false; }
  bool is_running() const { return this->state_ != State::STATE_STOPPED; }

  /// A disabled model stays out of memory, started or not. Saved across restarts.
  void enable() { this->set_enabled_(true); }
  void disable() { this->set_enabled_(false); }
  bool is_enabled() const { return this->enabled_; }

  void set_engine(AudioEngine *engine) { this->engine_ = engine; }
  /// The name must outlive the component; code generation passes a string literal.
  void set_wake_word(const char *wake_word) { this->wake_word_ = wake_word; }
  /// Quantized to 0-255 by code generation.
  void set_probability_cutoff(uint8_t cutoff) { this->probability_cutoff_ = cutoff; }
  void set_sliding_window_size(size_t size) { this->sliding_window_size_ = size; }
  void set_stop_after_detection(bool stop) { this->stop_after_detection_ = stop; }
  /// The class to detect, in a model whose output holds several. Set before the model loads.
  void set_output_index(uint8_t index) { this->output_index_ = index; }
  /// For a model without internal state: keep the latest input window and run the model on it every `interval`
  /// feature slices, once the window is full. 0 runs it once per full stride, as a streaming model needs.
  void set_inference_interval(uint8_t interval) { this->inference_interval_ = interval; }
  void set_preference_key(uint32_t key);
  Trigger<StringRef> *get_wake_word_detected_trigger() { return &this->wake_word_detected_trigger_; }

  /// True while the model waits for the task to load it.
  bool is_starting() const { return this->state_ == State::STATE_STARTING; }
  /// On the task: load or unload as asked; true while the model needs the task. Sets loaded after a load.
  bool service(bool paused, bool *loaded);
  /// On the task: run the model on one feature slice, when it listens.
  void process_features(const int8_t *features);
  /// On the main loop, with no task running: give up listening until the next start().
  void abort() {
    this->wanted_ = false;
    this->state_ = State::STATE_STOPPED;
  }

 protected:
  enum class State : uint8_t {
    STATE_STOPPED,
    STATE_STARTING,
    STATE_DETECTING,
  };
  enum class Error : uint8_t {
    ERROR_NONE,
    ERROR_MODEL,
    ERROR_INFERENCE,
  };

  bool load_streaming_model_();
  bool create_variables_();
  void unload_streaming_model_();
  /// Add one feature slice to the model input; true when the input is ready for an inference.
  bool add_features_(int8_t *input, const int8_t *features);
  /// Add one feature slice to the model input and invoke once the input is ready.
  bool invoke_on_(const int8_t *features);
  /// On the task: unload and report why.
  void fail_(Error error);
  void set_enabled_(bool enabled);
  bool should_listen_() const { return this->wanted_ && this->enabled_; }

  AudioEngine *engine_{nullptr};
  const char *wake_word_{""};
  Trigger<StringRef> wake_word_detected_trigger_;
  DetectionWindow window_;
  RAMUniquePtr<uint8_t[]> variable_arena_;
  RAMUniquePtr<int8_t[]> input_window_;  // only with an inference interval; the interpreter may reuse its input
  size_t sliding_window_size_{5};
  size_t base_arena_size_{0};  // the configured size, which a retry does not change
  size_t stride_{1};           // feature slices per inference, from the model input
  size_t stride_step_{0};
  size_t window_slices_{0};           // slices held by the input window
  size_t slices_since_inference_{0};  // only counted with an input window
  ESPPreferenceObject preference_;
  // Written by one side and read by the other.
  std::atomic<State> state_{State::STATE_STOPPED};
  std::atomic<Error> error_{Error::ERROR_NONE};
  std::atomic<uint8_t> wanted_{0};
  std::atomic<uint8_t> enabled_{1};
  std::atomic<uint8_t> detected_{0};
  std::atomic<uint8_t> detected_probability_{0};

  uint8_t output_index_{0};
  uint8_t inference_interval_{0};
  bool output_int8_{false};
  uint8_t probability_cutoff_{229};
  bool stop_after_detection_{true};
};

}  // namespace esphome::tflite_audio

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
