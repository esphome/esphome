#pragma once

#include "esphome/core/defines.h"

// ESP_PLATFORM: host tests build the runtime define without having FreeRTOS or the audio frontend.
#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "esphome/components/tflite_audio_engine/audio_engine.h"
#include "esphome/components/tflite_audio_window/detection_window.h"
#include "esphome/components/tflite_audio_window/input_assembler.h"
#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#include "esphome/core/automation.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/core/string_ref.h"

#include <atomic>
#include <functional>

namespace esphome::tflite_audio {

using tflite_audio_engine::AudioEngine;
using tflite_audio_engine::FEATURE_COUNT;
using tflite_audio_window::class_probability;
using tflite_audio_window::DetectionWindow;
using tflite_audio_window::InputAssembler;
using tflite_audio_window::is_probability_quantization;

/// @brief One streaming wake word model, on top of the tflite_micro_runtime component.
/// The AudioEngine feeds it feature slices. The runtime owns the model, its tensor arena and the interpreter;
/// this class provides the resource variables a streaming model keeps its state in, and decides on a detection.
/// The main loop asks for listening and reports the outcome. Loading, inference and unloading happen on the
/// engine's task, which is the only one to touch the model while it listens.
class TFLiteAudio final : public tflite_micro_runtime::TFLiteMicroHelper, public tflite_audio_engine::AudioConsumer {
 public:
  void setup() override;
  bool can_proceed() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  void start();
  void stop() { this->wanted_ = false; }
  /// The request, not the task: true from start() until stop(), a failure or disable(), so that a condition
  /// reads the same right after start() or stop() as it does a task cycle later.
  bool is_running() const { return this->should_listen_() && this->state_ != State::STATE_FAILED; }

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
  /// A voice activity model that must hear speech for a detection to count. It gates only while it listens.
  /// Put it on the same engine as the models it gates: across engines the result depends on task timing.
  void set_gate(TFLiteAudio *gate) { this->gate_ = gate; }
  /// Only track whether the average is above the cutoff, for the models this one gates; never detect.
  void set_gate_only(bool gate_only) { this->gate_only_ = gate_only; }
  /// Called on the main loop for each detection, with the window's average and highest probability (0-255).
  template<typename F> void add_on_detection_callback(F &&callback) {
    this->detection_callback_.add(std::forward<F>(callback));
  }
  const char *get_wake_word() const { return this->wake_word_; }
  uint8_t get_probability_cutoff() const { return this->probability_cutoff_; }
  /// While the window's average is above the cutoff. Updated on the engine's task after each inference.
  bool is_above_cutoff() const { return this->above_cutoff_; }
  Trigger<StringRef> *get_wake_word_detected_trigger() { return &this->wake_word_detected_trigger_; }

  /// True while the model waits for the task to load it.
  bool is_starting() const override { return this->state_ == State::STATE_STARTING; }
  /// On the task: load or unload as asked; true while the model needs the task. Sets loaded after a load.
  bool service(bool paused, bool *loaded) override;
  /// On the task: run the model on one feature slice, when it listens.
  void process_features(const int8_t *features) override;
  /// On the task, once every model of the engine has processed the slice: detect, so that a gate decides on the
  /// same slice whatever the order its models were added in.
  void check_detection() override;
  /// On the main loop, with no task running: give up listening until the next start().
  void abort() override {
    this->wanted_ = false;
    this->failed_ = true;
    this->state_ = State::STATE_STOPPED;
  }
  /// True when loading or inference failed, or the engine aborted, since the last start().
  bool has_failed() const { return this->failed_; }

 protected:
  enum class State : uint8_t {
    STATE_STOPPED,
    STATE_STARTING,
    STATE_DETECTING,
    STATE_FAILED,  // set by the task; the main loop reports it and stops the model
  };
  enum class Error : uint8_t {
    ERROR_MODEL,
    ERROR_INFERENCE,
  };

  bool load_streaming_model_();
  bool load_stateful_model_();
  bool create_variables_();
  bool unload_streaming_model_();  // false when the runtime refused, and the model is still loaded
  /// Add one feature slice to the model input and invoke once the input is ready.
  bool invoke_on_(const int8_t *features);
  /// On the task: unload and report why.
  void fail_(Error error);
  /// On the main loop: report the task's failure and give up until the next start().
  void apply_failure_();
  void set_enabled_(bool enabled);
  bool should_listen_() const { return this->wanted_ && this->enabled_; }
  /// On the task: whether a model gated by this one may detect. A gate that is not asked to listen lets everything
  /// pass; one that is, or that failed, lets nothing pass until it hears speech.
  bool gate_open_() const {
    if (this->failed_)
      return false;
    return !this->should_listen_() || (this->state_ == State::STATE_DETECTING && this->above_cutoff_);
  }

  AudioEngine *engine_{nullptr};
  const char *wake_word_{""};
  Trigger<StringRef> wake_word_detected_trigger_;
  CallbackManager<void(uint8_t, uint8_t)> detection_callback_;
  TFLiteAudio *gate_{nullptr};
  DetectionWindow window_;
  RAMUniquePtr<uint8_t[]> variable_arena_;
  size_t sliding_window_size_{5};
  size_t base_arena_size_{0};    // the configured size, which a retry does not change
  size_t proven_arena_size_{0};  // the size a stateful model last loaded with
  InputAssembler input_;
  ESPPreferenceObject preference_;
  // Written by one side and read by the other.
  std::atomic<State> state_{State::STATE_STOPPED};
  std::atomic<Error> error_{Error::ERROR_MODEL};
  std::atomic<uint8_t> wanted_{0};
  std::atomic<uint8_t> enabled_{1};
  std::atomic<uint8_t> detected_{0};
  std::atomic<uint8_t> detected_probability_{0};
  std::atomic<uint8_t> detected_maximum_{0};
  std::atomic<uint8_t> blocked_{0};
  std::atomic<bool> above_cutoff_{false};
  std::atomic<bool> failed_{false};  // since the last start(); keeps a gate that failed closed

  uint8_t output_index_{0};
  uint8_t inference_interval_{0};
  bool output_int8_{false};
  bool setup_done_{false};
  bool gate_only_{false};
  std::atomic<uint8_t> probability_cutoff_{229};  // the main loop may change it while the task reads it
  bool stop_after_detection_{true};
};

}  // namespace esphome::tflite_audio

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
