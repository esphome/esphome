#pragma once

#include "esphome/core/defines.h"

// ESP_PLATFORM: host tests build the runtime define without having FreeRTOS or the audio frontend.
#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "detection_window.h"

#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#include "esphome/core/automation.h"
#include "esphome/core/static_task.h"

#ifdef USE_OTA_STATE_LISTENER
#include "esphome/components/ota/ota_backend.h"
#endif

#include <atomic>
#include <memory>
#include <string>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#include <frontend.h>
#include <frontend_util.h>

namespace esphome::tflite_audio {

/// Spectrogram features per slice, which is what a micro_wake_word model is trained on.
static constexpr size_t FEATURE_COUNT = 40;

/// @brief Wake word detection with a streaming model, on top of the tflite_micro_runtime component.
///
/// A task of its own turns microphone audio into spectrogram features and runs the model on them. The runtime owns
/// the model, its tensor arena and the interpreter; this class provides the resource variables a streaming model
/// keeps its state in.
class TFLiteAudio final : public tflite_micro_runtime::TFLiteMicroHelper
#ifdef USE_OTA_STATE_LISTENER
    ,
                          public ota::OTAGlobalStateListener
#endif
{
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

#ifdef USE_OTA_STATE_LISTENER
  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *comp) override;
#endif

  void start();
  void stop() { this->want_running_ = false; }
  bool is_running() const { return this->state_ != State::STATE_STOPPED; }

  void set_microphone_source(microphone::MicrophoneSource *source) { this->microphone_source_ = source; }
  /// The name must outlive the component; code generation passes a string literal.
  void set_wake_word(const char *wake_word) { this->wake_word_ = wake_word; }
  /// Quantized to 0-255 by code generation.
  void set_probability_cutoff(uint8_t cutoff) { this->probability_cutoff_ = cutoff; }
  void set_sliding_window_size(size_t size) { this->sliding_window_size_ = size; }
  void set_features_step_size(uint8_t ms) { this->features_step_size_ = ms; }
  void set_stop_after_detection(bool stop) { this->stop_after_detection_ = stop; }
  void set_task_stack_in_psram(bool in_psram) { this->task_stack_in_psram_ = in_psram; }
  Trigger<std::string> *get_wake_word_detected_trigger() { return &this->wake_word_detected_trigger_; }

 protected:
  enum class State : uint8_t {
    STATE_STOPPED,
    STATE_STARTING,
    STATE_DETECTING,
    STATE_STOPPING,
  };

  static void inference_task(void *params);
  /// Capture and infer until asked to stop or something fails. Runs on the inference task.
  void run_detection_();
  bool load_streaming_model_();
  void unload_streaming_model_();
  /// Add one feature slice to the model input and invoke once the input holds a full stride.
  bool process_features_(const int8_t *features);
  /// Consume samples until the frontend emits a slice; false when it needs more samples.
  bool generate_features_(const int16_t *samples, size_t count, int8_t *features, size_t *consumed);

  microphone::MicrophoneSource *microphone_source_{nullptr};
  const char *wake_word_{""};
  Trigger<std::string> wake_word_detected_trigger_;

  std::weak_ptr<ring_buffer::RingBuffer> ring_buffer_;
  DetectionWindow window_;
  struct FrontendConfig frontend_config_{};
  struct FrontendState frontend_state_{};
  EventGroupHandle_t event_group_{nullptr};
  StaticTask task_;
  uint8_t *variable_arena_{nullptr};

  size_t sliding_window_size_{5};
  size_t stride_{1};  // feature slices per inference, from the model input
  size_t stride_step_{0};
  std::atomic<uint8_t> detected_probability_{0};
  uint8_t probability_cutoff_{229};
  uint8_t features_step_size_{10};
  State state_{State::STATE_STOPPED};
  bool want_running_{false};
  bool stop_after_detection_{true};
  bool task_stack_in_psram_{false};
};

}  // namespace esphome::tflite_audio

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
