#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32

#include "audio_consumer.h"

#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"

#ifdef USE_OTA_STATE_LISTENER
#include "esphome/components/ota/ota_backend.h"
#endif

#include <atomic>
#include <memory>
#include <span>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#include <frontend.h>
#include <frontend_util.h>

namespace esphome::tflite_audio_engine {

/// @brief One audio capture and feature extraction for every model on the same microphone.
/// A task of its own turns the audio into spectrogram features once and hands each slice to the models that are
/// listening. It runs only while a model wants to listen, and loads and unloads the models as they come and go.
class AudioEngine final : public Component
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

  /// Code generation calls this once, with static storage for every model, before adding the models.
  void set_model_storage(std::span<AudioConsumer *> storage) { this->models_.init(storage); }
  void add_model(AudioConsumer *model) { this->models_.push_back(model); }
  /// Main loop only. True until the task is gone and the microphone source is stopped.
  bool is_task_running() const { return this->task_exists_; }
  void set_microphone_source(microphone::MicrophoneSource *source) { this->microphone_source_ = source; }
  void set_features_step_size(uint8_t ms) { this->features_step_size_ = ms; }
  void set_task_stack_in_psram(bool in_psram) { this->task_stack_in_psram_ = in_psram; }
  /// The audio the capture buffer holds, from 120 ms (one feature window) to 1 s.
  void set_ring_buffer_duration_ms(uint16_t ms) { this->ring_buffer_duration_ms_ = ms; }
  /// The core the task runs on; tskNO_AFFINITY lets the scheduler choose.
  void set_task_core(BaseType_t core) { this->task_core_ = core; }

 protected:
  static void inference_task(void *params);
  /// Capture and infer until no model listens or the buffers cannot be allocated. Runs on the task.
  void run_();
  /// Consume samples until the frontend emits a slice; false when it needs more samples.
  bool generate_features_(const int16_t *samples, size_t count, int8_t *features, size_t *consumed);
  /// Whether an OTA update asks the task to pause; asked again before each load and inference.
  bool is_paused_() const;
  /// Create the task for the models that are waiting to listen, and start the audio.
  void start_task_();
  /// Stop every model, after a failure that none of them can work around.
  void abort_models_();

  microphone::MicrophoneSource *microphone_source_{nullptr};
  StaticFixedVector<AudioConsumer *> models_;
  std::weak_ptr<ring_buffer::RingBuffer> ring_buffer_;
  Mutex ring_buffer_mutex_;  // guards ring_buffer_, which a microphone callback may read as it is replaced
  struct FrontendConfig frontend_config_{};
  struct FrontendState frontend_state_{};
  EventGroupHandle_t event_group_{nullptr};
#ifdef USE_OTA_STATE_LISTENER
  std::atomic<ota::OTAComponent *> ota_owner_{nullptr};  // the update that paused the task
#endif
  StaticTask task_;
  RateLimiter<10000> full_buffer_warning_;

  BaseType_t task_core_{tskNO_AFFINITY};
  uint16_t ring_buffer_duration_ms_{120};
  uint8_t features_step_size_{10};
  bool task_exists_{false};
  bool task_stack_in_psram_{false};
};

}  // namespace esphome::tflite_audio_engine

#endif  // USE_ESP32
