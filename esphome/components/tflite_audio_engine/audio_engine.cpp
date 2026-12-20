#include "audio_engine.h"

#ifdef USE_ESP32

#include "esphome/components/audio/audio_transfer_buffer.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::tflite_audio_engine {

ESPHOME_LOG_TAG(TAG, "tflite_audio_engine");

namespace {
// Scales one frontend value (about 0 to 670) to the int8 range the models were trained on: the TFLite audio
// frontend's value * 256 / (25.6 * 26.0) - 128, in integers.
constexpr int8_t quantize_feature(uint16_t value) {
  const int32_t scaled = (value * 256 + 333) / 666 + INT8_MIN;
  return static_cast<int8_t>(scaled < INT8_MIN ? INT8_MIN : (scaled > INT8_MAX ? INT8_MAX : scaled));
}

#ifdef USE_TFLITE_AUDIO_ENGINE_LUT
// Every frontend value from 0 up to the first one that saturates at INT8_MAX (663). The table is built at compile
// time, so it lives in flash and every engine shares it.
constexpr size_t FEATURE_LUT_SIZE = 663;
struct FeatureLut {
  int8_t values[FEATURE_LUT_SIZE];
  constexpr FeatureLut() : values{} {
    for (size_t i = 0; i < FEATURE_LUT_SIZE; i++)
      this->values[i] = quantize_feature(static_cast<uint16_t>(i));
  }
};
constexpr FeatureLut FEATURE_LUT{};
#endif

}  // namespace

enum EventBit : uint32_t {
  COMMAND_PAUSE = 1 << 0,  // set for the duration of an OTA update
  COMMAND_RESET_BUFFER = 1 << 1,
  TASK_STOPPED = 1 << 2,
  ERROR_MEMORY = 1 << 3,
  WARNING_FULL_BUFFER = 1 << 4,
};

// Everything one run of the task can leave behind. A pause request outlives it.
constexpr uint32_t RUN_BITS = COMMAND_RESET_BUFFER | TASK_STOPPED | ERROR_MEMORY | WARNING_FULL_BUFFER;

#ifdef CONFIG_IDF_TARGET_ESP32P4
// The PIE kernels need more stack than the other variants.
constexpr uint32_t TASK_STACK_SIZE = 8192;
#else
constexpr uint32_t TASK_STACK_SIZE = 6144;
#endif
constexpr UBaseType_t TASK_PRIORITY = 3;
constexpr uint32_t DATA_TIMEOUT_MS = 50;
constexpr uint32_t NO_AUDIO_WARNING_MS = 10000;

void AudioEngine::setup() {
  // The preprocessor settings the streaming wake word models are trained with.
  this->frontend_config_.window.size_ms = 30;
  this->frontend_config_.window.step_size_ms = this->features_step_size_;
  this->frontend_config_.filterbank.num_channels = FEATURE_COUNT;
  this->frontend_config_.filterbank.lower_band_limit = 125.0f;
  this->frontend_config_.filterbank.upper_band_limit = 7500.0f;
  this->frontend_config_.noise_reduction.smoothing_bits = 10;
  this->frontend_config_.noise_reduction.even_smoothing = 0.025f;
  this->frontend_config_.noise_reduction.odd_smoothing = 0.06f;
  this->frontend_config_.noise_reduction.min_signal_remaining = 0.05f;
  this->frontend_config_.pcan_gain_control.enable_pcan = true;
  this->frontend_config_.pcan_gain_control.strength = 0.95f;
  this->frontend_config_.pcan_gain_control.offset = 80.0f;
  this->frontend_config_.pcan_gain_control.gain_bits = 21;
  this->frontend_config_.log_scale.enable_log = true;
  this->frontend_config_.log_scale.scale_shift = 6;

  this->event_group_ = xEventGroupCreate();
  if (this->event_group_ == nullptr) {
    // Not mark_failed(message): that allocates, and there is no heap left to do it with.
    ESP_LOGE(TAG, "Failed to create the event group");
    this->mark_failed();
    return;
  }

  this->microphone_source_->add_data_callback([this](const microphone::AudioCapture &capture) {
    std::shared_ptr<ring_buffer::RingBuffer> buffer;
    {
      LockGuard guard(this->ring_buffer_mutex_);
      buffer = this->ring_buffer_.lock();
    }
    // A chunk is accepted whole or not at all, and only the task may empty a full buffer.
    if (buffer != nullptr &&
        buffer->write_without_replacement(capture.data.data(), capture.data.size(), 0, false) == 0) {
      xEventGroupSetBits(this->event_group_, WARNING_FULL_BUFFER | COMMAND_RESET_BUFFER);
    }
  });

#ifdef USE_OTA_STATE_LISTENER
  ota::get_global_ota_callback()->add_global_state_listener(this);
#endif
}

void AudioEngine::dump_config() {
  ESP_LOGCONFIG(TAG,
                "TFLite Audio engine:\n"
                "  Models: %zu\n"
                "  Feature step size: %u ms\n"
                "  Ring buffer: %u ms",
                this->models_.size(), this->features_step_size_, this->ring_buffer_duration_ms_);
  if (this->task_core_ == tskNO_AFFINITY) {
    ESP_LOGCONFIG(TAG, "  Task core: any");
  } else {
    ESP_LOGCONFIG(TAG, "  Task core: %d", static_cast<int>(this->task_core_));
  }
}

#ifdef USE_OTA_STATE_LISTENER
void AudioEngine::on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *comp) {
  if (this->event_group_ == nullptr)
    return;
  // The task pauses itself between inferences. Suspending it could stop it while it holds the shared invoke lock.
  // Only the update that paused the task may resume it: a second update that is refused while one runs
  // reports an error of its own, which must not end the pause of the first.
  if (state == ota::OTA_STARTED) {
    ota::OTAComponent *none = nullptr;
    if (this->ota_owner_.compare_exchange_strong(none, comp))
      xEventGroupSetBits(this->event_group_, COMMAND_PAUSE);
  } else if (state == ota::OTA_ERROR || state == ota::OTA_ABORT) {
    ota::OTAComponent *owner = comp;
    if (this->ota_owner_.compare_exchange_strong(owner, nullptr))
      xEventGroupClearBits(this->event_group_, COMMAND_PAUSE);
  }
}
#endif

void AudioEngine::loop() {
  const uint32_t bits = xEventGroupGetBits(this->event_group_);
  if (bits & WARNING_FULL_BUFFER) {
    xEventGroupClearBits(this->event_group_, WARNING_FULL_BUFFER);
    // Audio dropped during an OTA update or while a model loads is expected.
    bool expected = bits & COMMAND_PAUSE;
    for (AudioConsumer *model : this->models_)
      expected |= model->is_starting();
    if (!expected && this->full_buffer_warning_.allow(App.get_loop_component_start_time())) {
      ESP_LOGW(TAG, "Audio buffer full, dropping audio; detection is less accurate for a moment");
    }
  }

  if (this->task_exists_) {
    // Retried on a later loop while the task is still running on the other core.
    if (!(bits & TASK_STOPPED) || !this->task_.deallocate())
      return;
    this->task_exists_ = false;
    // Here and not on the task: a source may enable a component loop, which only the main loop may do.
    this->microphone_source_->stop();
    xEventGroupClearBits(this->event_group_, RUN_BITS);
    if (bits & ERROR_MEMORY) {
      ESP_LOGE(TAG, "Detection stopped: could not allocate the audio buffers");
      this->abort_models_();
      return;
    }
  }

  // Also covers a model that was started while the task was on its way out.
  for (AudioConsumer *model : this->models_) {
    if (model->is_starting()) {
      this->start_task_();
      return;
    }
  }
}

void AudioEngine::start_task_() {
  // Set up here: the setup uses floating point, which would pin the task to a core.
  if (!FrontendPopulateState(&this->frontend_config_, &this->frontend_state_,
                             this->microphone_source_->get_audio_stream_info().get_sample_rate())) {
    ESP_LOGE(TAG, "Could not set up the audio frontend");
    FrontendFreeStateContents(&this->frontend_state_);  // what the failed setup had allocated
    this->abort_models_();
  } else if (!this->task_.create(AudioEngine::inference_task, "tflite_audio", TASK_STACK_SIZE, this, TASK_PRIORITY,
                                 this->task_stack_in_psram_, this->task_core_)) {
    ESP_LOGE(TAG, "Could not create the inference task");
    FrontendFreeStateContents(&this->frontend_state_);
    this->abort_models_();
  } else {
    this->task_exists_ = true;
    this->microphone_source_->start();
  }
}

void AudioEngine::abort_models_() {
  for (AudioConsumer *model : this->models_)
    model->abort();
}

void AudioEngine::inference_task(void *params) {
  auto *engine = static_cast<AudioEngine *>(params);
  engine->run_();  // returns, so its objects are destroyed before the task is
  FrontendFreeStateContents(&engine->frontend_state_);
  xEventGroupSetBits(engine->event_group_, TASK_STOPPED);
  engine->enable_loop_soon_any_context();  // so a raised loop_interval does not delay the cleanup
  vTaskSuspend(nullptr);                   // until loop() deletes the task
}

void AudioEngine::run_() {
  const auto &stream_info = this->microphone_source_->get_audio_stream_info();
  const size_t bytes_per_frame = stream_info.frames_to_bytes(1);
  // A multiple of the frame size, so the wrap boundary never splits a sample.
  const size_t buffer_size =
      (stream_info.ms_to_bytes(this->ring_buffer_duration_ms_) / bytes_per_frame) * bytes_per_frame;
  std::shared_ptr<ring_buffer::RingBuffer> buffer = ring_buffer::RingBuffer::create(buffer_size);
  std::unique_ptr<audio::RingBufferAudioSource> source;
  if (buffer != nullptr) {
    source = audio::RingBufferAudioSource::create(buffer, stream_info.ms_to_bytes(this->features_step_size_),
                                                  static_cast<uint8_t>(bytes_per_frame));
  }
  if (source == nullptr) {
    xEventGroupSetBits(this->event_group_, ERROR_MEMORY);
    return;
  }

  {
    LockGuard guard(this->ring_buffer_mutex_);
    this->ring_buffer_ = buffer;
  }
  uint32_t last_audio_ms = millis();
  int8_t features[FEATURE_COUNT];
  while (true) {
    bool listening = false;
    bool loaded = false;
    for (AudioConsumer *model : this->models_)
      listening |= model->service(this->is_paused_(), &loaded);
    if (!listening)
      return;
    if (this->is_paused_()) {
      last_audio_ms = millis();
      vTaskDelay(pdMS_TO_TICKS(DATA_TIMEOUT_MS));
      continue;
    }
    // Loading takes longer than the buffer lasts, so what piled up meanwhile is dropped without a warning.
    if (loaded || (xEventGroupGetBits(this->event_group_) & COMMAND_RESET_BUFFER)) {
      source->clear_buffered_data();
      xEventGroupClearBits(this->event_group_,
                           loaded ? COMMAND_RESET_BUFFER | WARNING_FULL_BUFFER : COMMAND_RESET_BUFFER);
    }
    source->fill(pdMS_TO_TICKS(DATA_TIMEOUT_MS));
    if (source->available() > 0) {
      last_audio_ms = millis();
    } else if (millis() - last_audio_ms >= NO_AUDIO_WARNING_MS) {
      ESP_LOGW(TAG, "No audio from the microphone");
      last_audio_ms = millis();
    }
    // The frontend consumes at least one sample per call, so this terminates.
    while (source->available() >= sizeof(int16_t)) {
      size_t consumed = 0;
      const bool generated = this->generate_features_(reinterpret_cast<const int16_t *>(source->data()),
                                                      source->available() / sizeof(int16_t), features, &consumed);
      source->consume(consumed * sizeof(int16_t));
      if (!generated)
        continue;
      for (AudioConsumer *model : this->models_) {
        if (this->is_paused_())
          break;
        model->process_features(features);
      }
      if (this->is_paused_())
        break;  // the slice is abandoned
      for (AudioConsumer *model : this->models_)
        model->check_detection();
    }
  }
}

bool AudioEngine::is_paused_() const { return xEventGroupGetBits(this->event_group_) & COMMAND_PAUSE; }

bool AudioEngine::generate_features_(const int16_t *samples, size_t count, int8_t *features, size_t *consumed) {
  const struct FrontendOutput output = FrontendProcessSamples(&this->frontend_state_, samples, count, consumed);
  if (output.size == 0)
    return false;
  for (size_t i = 0; i < output.size; i++) {
#ifdef USE_TFLITE_AUDIO_ENGINE_LUT
    // The table covers every value below the one that already saturates at INT8_MAX.
    features[i] = output.values[i] < FEATURE_LUT_SIZE ? FEATURE_LUT.values[output.values[i]] : INT8_MAX;
#else
    features[i] = quantize_feature(output.values[i]);
#endif
  }
  return true;
}

}  // namespace esphome::tflite_audio_engine

#endif  // USE_ESP32
