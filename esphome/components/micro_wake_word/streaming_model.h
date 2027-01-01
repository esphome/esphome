#pragma once

#ifdef USE_ESP32

#include "preprocessor_settings.h"
#include "model_data.h"

#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#include <atomic>
#include <cmath>
#include <memory>
#include <tensorflow/lite/micro/c/common.h>
#include <tensorflow/lite/micro/micro_interpreter.h>
#include <tensorflow/lite/micro/micro_mutable_op_resolver.h>

namespace esphome::micro_wake_word {

static const uint8_t MIN_SLICES_BEFORE_DETECTION = 100;
static const uint32_t STREAMING_MODEL_VARIABLE_ARENA_SIZE = 1024;

struct DetectionEvent {
  std::string *wake_word;
  const std::string *id{nullptr};
  bool detected;
  bool partially_detection;  // Set if the most recent probability exceed the threshold, but the sliding window average
                             // hasn't yet
  uint8_t max_probability;
  uint8_t average_probability;
  uint8_t probability_cutoff{0};
  bool blocked_by_vad = false;
};

/// Whether an 8-bit output is quantized as a probability: the raw value, offset by the lowest one of its
/// type, counts 256ths. The softmax and sigmoid kernels produce this.
inline bool is_probability_quantization(bool is_int8, float scale, int zero_point) {
  return std::fabs(scale - 1.0f / 256.0f) < 1e-6f && zero_point == (is_int8 ? INT8_MIN : 0);
}

class StreamingModel {
 public:
  // Runtime models are heap owned and destroyed while the device is running, so freeing the arenas cannot
  // depend on the owner calling unload_model() first. unload_model() is not virtual and is safe to repeat.
  virtual ~StreamingModel() { this->unload_model(); }

  virtual void log_model_config() = 0;
  virtual DetectionEvent determine_detected() = 0;

  // Performs inference on the given features.
  //  - If the model is enabled but not loaded, it will load it
  //  - If the model is disabled but loaded, it will unload it
  // Returns true if successful or false if there is an error
  bool perform_streaming_inference(const int8_t features[PREPROCESSOR_FEATURE_SIZE]);

  /// @brief Sets all recent_streaming_probabilities to 0 and resets the ignore window count
  void reset_probabilities();

  /// @brief Destroys the TFLite interpreter and frees the tensor and variable arenas' memory
  void unload_model();

  /// @brief Enable the model. The next performing_streaming_inference call will load it.
  virtual void enable() { this->enabled_ = true; }

  /// @brief Disable the model. The next performing_streaming_inference call will unload it.
  virtual void disable() { this->enabled_ = false; }

  /// @brief Selects the class to detect in a model whose output has several. Set before the model is loaded.
  void set_output_index(uint8_t output_index) { this->output_index_ = output_index; }

  /// @brief For a model without internal state: keep the latest input window and run the model on it every
  /// `interval` feature slices, once the window has filled. 0 runs it on consecutive windows. A streaming
  /// model keeps its own history and must not use this. Set before the model is loaded.
  void set_inference_interval(uint8_t interval) { this->inference_interval_ = interval; }

  /// @brief Return true if the model is enabled.
  bool is_enabled() const { return this->enabled_; }

  /// @brief Return true if the model has usable data. A model without it can never be loaded or run.
  bool has_model_data() const { return this->model_start_ != nullptr; }

  bool get_unprocessed_probability_status() const { return this->unprocessed_probability_status_; }

  // Quantized probability cutoffs mapping 0.0 - 1.0 to 0 - 255
  uint8_t get_default_probability_cutoff() const { return this->default_probability_cutoff_; }
  uint8_t get_probability_cutoff() const { return this->probability_cutoff_; }
  void set_probability_cutoff(uint8_t probability_cutoff) { this->probability_cutoff_ = probability_cutoff; }

 protected:
  /// @brief Allocates tensor and variable arenas and sets up the model interpreter
  /// @return True if successful, false otherwise
  bool load_model_();
  /// @brief Probes the actual required tensor arena size by trial allocation.
  /// Tries the manifest size first, then 2x if that fails.
  /// @return The required arena size rounded up to 16-byte alignment, or 0 on failure.
  size_t probe_arena_size_();
  /// @brief Returns true if successfully registered the streaming model's TensorFlow operations
  bool register_streaming_ops_(tflite::MicroMutableOpResolver<21> &op_resolver);
  /// @brief Adds a feature slice to the model's input; true when the input is ready for an inference.
  bool add_features_(const int8_t features[PREPROCESSOR_FEATURE_SIZE]);

  tflite::MicroMutableOpResolver<21> streaming_op_resolver_;

  bool loaded_{false};
  std::atomic<uint8_t> enabled_{true};
  bool tensor_arena_size_probed_{false};
  bool unprocessed_probability_status_{false};
  uint8_t current_stride_step_{0};
  uint8_t output_index_{0};
  uint8_t inference_interval_{0};
  uint8_t window_slices_{0};           // slices held by the sliding input window
  uint8_t slices_since_inference_{0};  // only counted with a sliding input window
  // Only with an inference interval; the interpreter may reuse its input tensor.
  RAMUniquePtr<int8_t[]> window_;
  int16_t ignore_windows_{-MIN_SLICES_BEFORE_DETECTION};

  uint8_t default_probability_cutoff_;
  uint8_t probability_cutoff_;
  size_t sliding_window_size_;

  size_t last_n_index_{0};
  size_t tensor_arena_size_;
  std::vector<uint8_t> recent_streaming_probabilities_;

  const uint8_t *model_start_{nullptr};
#ifdef USE_MICRO_WAKE_WORD_INTERNAL_RAM
  size_t model_size_{0};
  RAMUniquePtr<uint8_t[]> model_copy_;
#endif
  uint8_t *tensor_arena_{nullptr};
  uint8_t *var_arena_{nullptr};
  std::unique_ptr<tflite::MicroInterpreter> interpreter_;
  tflite::MicroResourceVariables *mrv_{nullptr};
  tflite::MicroAllocator *ma_{nullptr};
};

class WakeWordModel final : public StreamingModel {
 public:
  /// @brief Constructs a wake word model object with compile-time model data
  /// @param id (std::string) identifier for this model
  /// @param model_start (const uint8_t *) pointer to the start of the model's TFLite FlatBuffer
  /// @param model_size (size_t) size of the compiled-in model data
  /// @param default_probability_cutoff (uint8_t) probability cutoff for accepting the wake word has been said
  /// @param sliding_window_average_size (size_t) the length of the sliding window computing the mean rolling
  ///                                    probability
  /// @param wake_word (std::string) Friendly name of the wake word
  /// @param tensor_arena_size (size_t) Size in bytes for allocating the tensor arena
  /// @param default_enabled (bool) If true, it will be enabled by default on first boot
  /// @param internal_only (bool) If true, the model will not be exposed to HomeAssistant as an available model
  WakeWordModel(const std::string &id, const uint8_t *model_start, size_t model_size,
                uint8_t default_probability_cutoff, size_t sliding_window_average_size, const std::string &wake_word,
                size_t tensor_arena_size, bool default_enabled, bool internal_only);

  /// @brief Constructs a wake word model object with a runtime-downloaded model
  /// @param id (std::string) identifier for this model
  /// @param model_data (std::shared_ptr<ModelData>) owning handle to the downloaded model buffer; must be valid
  /// @param default_probability_cutoff (uint8_t) probability cutoff for accepting the wake word has been said
  /// @param sliding_window_average_size (size_t) the length of the sliding window computing the mean rolling
  ///                                    probability
  /// @param wake_word (std::string) Friendly name of the wake word
  /// @param trained_languages (std::vector<std::string>) Languages the model was trained on
  /// @param tensor_arena_size (size_t) Size in bytes for allocating the tensor arena
  WakeWordModel(const std::string &id, std::shared_ptr<ModelData> model_data, uint8_t default_probability_cutoff,
                size_t sliding_window_average_size, const std::string &wake_word,
                std::vector<std::string> trained_languages, size_t tensor_arena_size);

  // model_data_ is a member of this class, so it is destroyed before ~StreamingModel() runs. Unload here, while
  // the buffer is still alive, so the interpreter is never torn down over freed model data.
  ~WakeWordModel() override { this->unload_model(); }

  void log_model_config() override;

  /// @brief Checks for the wake word by comparing the mean probability in the sliding window with the probability
  /// cutoff
  /// @return True if wake word is detected, false otherwise
  DetectionEvent determine_detected() override;

#ifdef USE_MICRO_WAKE_WORD_PLAYBACK
  void restart_playback_stream() {
    // Clear the streaming state in place. Unloading would free and reallocate the arenas at
    // every pause in playback.
    if (this->interpreter_ != nullptr && this->interpreter_->Reset() != kTfLiteOk)
      this->unload_model();
    this->reset_probabilities();
    this->current_stride_step_ = 0;
    // A windowed model must not score slices from before the pause
    this->window_slices_ = 0;
    this->slices_since_inference_ = 0;
    this->unprocessed_probability_status_ = false;
  }
  bool playback_detected() {
    // A reference hit never fires an automation, so it needs no microphone cooldown.
    this->ignore_windows_ = 0;
    return this->determine_detected().detected;
  }
#endif

  const std::string &get_id() const { return this->id_; }
  const std::string &get_wake_word() const { return this->wake_word_; }

  void add_trained_language(const std::string &language) { this->trained_languages_.push_back(language); }
  const std::vector<std::string> &get_trained_languages() const { return this->trained_languages_; }

  /// @brief Enable the model and save to flash. The next performing_streaming_inference call will load it.
  void enable() override { this->set_enabled_(true); }

  /// @brief Disable the model and save to flash. The next performing_streaming_inference call will unload it.
  void disable() override { this->set_enabled_(false); }

  bool get_internal_only() { return this->internal_only_; }

 protected:
  void set_enabled_(bool enabled);

  // Kept for runtime-downloaded models so the model buffer stays alive for the model's lifetime.
  // Null for compiled-in models (their data lives in flash).
  std::shared_ptr<ModelData> model_data_;

  std::string id_;
  std::string wake_word_;
  std::vector<std::string> trained_languages_;

  bool internal_only_;

  ESPPreferenceObject pref_;
};

class VADModel final : public StreamingModel {
 public:
  VADModel(const uint8_t *model_start, size_t model_size, uint8_t default_probability_cutoff,
           size_t sliding_window_size, size_t tensor_arena_size);

  void log_model_config() override;

  /// @brief Checks for voice activity by comparing the max probability in the sliding window with the probability
  /// cutoff
  /// @return True if voice activity is detected, false otherwise
  DetectionEvent determine_detected() override;
};

}  // namespace esphome::micro_wake_word

#endif
