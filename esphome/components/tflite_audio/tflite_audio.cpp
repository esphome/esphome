#include "tflite_audio.h"

// ESP_PLATFORM: host tests build the runtime define without having FreeRTOS or the audio frontend.
#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "esphome/components/audio/audio_transfer_buffer.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cstring>

#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"

namespace esphome::tflite_audio {

ESPHOME_LOG_TAG(TAG, "tflite_audio");

namespace {

enum EventBit : uint32_t {
  COMMAND_STOP = 1 << 0,
  COMMAND_PAUSE = 1 << 1,  // set for the duration of an OTA update
  COMMAND_RESET_BUFFER = 1 << 2,
  TASK_RUNNING = 1 << 3,
  TASK_STOPPED = 1 << 4,
  DETECTED = 1 << 5,
  ERROR_MEMORY = 1 << 6,
  ERROR_MODEL = 1 << 7,
  ERROR_INFERENCE = 1 << 8,
  WARNING_FULL_BUFFER = 1 << 9,
};

constexpr uint32_t ERROR_BITS = ERROR_MEMORY | ERROR_MODEL | ERROR_INFERENCE;
// Everything one run of the task can leave behind. A pause request outlives it.
constexpr uint32_t RUN_BITS =
    COMMAND_STOP | COMMAND_RESET_BUFFER | TASK_RUNNING | TASK_STOPPED | DETECTED | ERROR_BITS | WARNING_FULL_BUFFER;

#ifdef CONFIG_IDF_TARGET_ESP32P4
// The PIE kernels need more stack than the other variants.
constexpr uint32_t TASK_STACK_SIZE = 8192;
#else
constexpr uint32_t TASK_STACK_SIZE = 6144;
#endif
constexpr UBaseType_t TASK_PRIORITY = 3;
constexpr uint32_t DATA_TIMEOUT_MS = 50;
constexpr uint32_t RING_BUFFER_DURATION_MS = 120;
constexpr size_t VARIABLE_ARENA_SIZE = 1024;
constexpr int MAX_RESOURCE_VARIABLES = 20;

}  // namespace

void TFLiteAudio::setup() {
  TFLiteMicroHelper::setup();  // checks the model data; the load is left to the task
  if (this->is_failed())
    return;

  // The preprocessor settings micro_wake_word models are trained with.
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

  this->window_.init(this->sliding_window_size_);
  this->event_group_ = xEventGroupCreate();
  if (this->event_group_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to create the event group"));
    return;
  }

  this->microphone_source_->add_data_callback([this](const microphone::AudioCapture &capture) {
    std::shared_ptr<ring_buffer::RingBuffer> buffer = this->ring_buffer_.lock();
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

void TFLiteAudio::dump_config() {
  TFLiteMicroHelper::dump_config();
  ESP_LOGCONFIG(TAG,
                "TFLite Audio:\n"
                "  Wake word: %s\n"
                "  Probability cutoff: %.2f\n"
                "  Sliding window size: %zu\n"
                "  Feature step size: %u ms",
                this->wake_word_, this->probability_cutoff_ / 255.0f, this->sliding_window_size_,
                this->features_step_size_);
}

#ifdef USE_OTA_STATE_LISTENER
void TFLiteAudio::on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *comp) {
  if (this->event_group_ == nullptr)
    return;
  // The task pauses itself between inferences. Suspending it could stop it while it holds the shared invoke lock.
  if (state == ota::OTA_STARTED) {
    xEventGroupSetBits(this->event_group_, COMMAND_PAUSE);
  } else if (state == ota::OTA_ERROR || state == ota::OTA_ABORT) {
    xEventGroupClearBits(this->event_group_, COMMAND_PAUSE);
  }
}
#endif

void TFLiteAudio::start() {
  if (!this->is_ready() || this->is_failed()) {
    ESP_LOGW(TAG, "Detection can't start, the component is not set up");
    return;
  }
  this->want_running_ = true;
}

// The base loop() delivers on_result, which this component does not offer, and then disables itself.
void TFLiteAudio::loop() {
  const uint32_t bits = xEventGroupGetBits(this->event_group_);
  // TASK_STOPPED stays set until the task is freed.
  xEventGroupClearBits(this->event_group_, bits & (TASK_RUNNING | DETECTED | ERROR_BITS | WARNING_FULL_BUFFER));

  if (bits & ERROR_BITS) {
    const LogString *reason = LOG_STR("inference failed");
    if (bits & ERROR_MEMORY) {
      reason = LOG_STR("could not allocate the audio buffers");
    } else if (bits & ERROR_MODEL) {
      reason = LOG_STR("could not load the model");
    }
    ESP_LOGE(TAG, "Detection stopped: %s", LOG_STR_ARG(reason));
    this->want_running_ = false;  // until the next start()
  }
  if (bits & WARNING_FULL_BUFFER) {
    ESP_LOGW(TAG, "Audio buffer full, dropping audio; detection is less accurate for a moment");
  }
  if ((bits & TASK_RUNNING) && this->state_ == State::STATE_STARTING)
    this->state_ = State::STATE_DETECTING;

  if ((bits & DETECTED) && this->want_running_) {
    ESP_LOGD(TAG, "Detected '%s' with an average probability of %.2f", this->wake_word_,
             this->detected_probability_.load() / 255.0f);
    if (this->stop_after_detection_)
      this->stop();
    // After stop(), so an automation can call start() again.
    this->wake_word_detected_trigger_.trigger(this->wake_word_);
  }

  // Retried on a later loop while the task is still running on the other core.
  if ((bits & TASK_STOPPED) && this->task_.deallocate()) {
    xEventGroupClearBits(this->event_group_, RUN_BITS);
    this->state_ = State::STATE_STOPPED;
  }

  if (this->state_ == State::STATE_STOPPED && this->want_running_) {
    // Set up here: the setup uses floating point, which would pin the task to a core.
    if (!FrontendPopulateState(&this->frontend_config_, &this->frontend_state_,
                               this->microphone_source_->get_audio_stream_info().get_sample_rate())) {
      ESP_LOGE(TAG, "Could not set up the audio frontend");
      this->want_running_ = false;
    } else if (!this->task_.create(TFLiteAudio::inference_task, "tflite_audio", TASK_STACK_SIZE, this, TASK_PRIORITY,
                                   this->task_stack_in_psram_)) {
      ESP_LOGE(TAG, "Could not create the inference task");
      FrontendFreeStateContents(&this->frontend_state_);
      this->want_running_ = false;
    } else {
      this->state_ = State::STATE_STARTING;
    }
  } else if (this->state_ == State::STATE_DETECTING && !this->want_running_) {
    this->state_ = State::STATE_STOPPING;
    xEventGroupSetBits(this->event_group_, COMMAND_STOP);
  }
}

void TFLiteAudio::inference_task(void *params) {
  auto *audio = static_cast<TFLiteAudio *>(params);
  audio->run_detection_();  // returns, so its objects are destroyed before the task is
  audio->microphone_source_->stop();
  audio->unload_streaming_model_();
  FrontendFreeStateContents(&audio->frontend_state_);
  xEventGroupSetBits(audio->event_group_, TASK_STOPPED);
  vTaskSuspend(nullptr);  // until loop() deletes the task
}

void TFLiteAudio::run_detection_() {
  const auto &stream_info = this->microphone_source_->get_audio_stream_info();
  const size_t bytes_per_frame = stream_info.frames_to_bytes(1);
  // A multiple of the frame size, so the wrap boundary never splits a sample.
  const size_t buffer_size = (stream_info.ms_to_bytes(RING_BUFFER_DURATION_MS) / bytes_per_frame) * bytes_per_frame;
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
  if (!this->load_streaming_model_()) {
    xEventGroupSetBits(this->event_group_, ERROR_MODEL);
    return;
  }

  this->ring_buffer_ = buffer;
  this->microphone_source_->start();
  xEventGroupSetBits(this->event_group_, TASK_RUNNING);

  int8_t features[FEATURE_COUNT];
  for (uint32_t bits = xEventGroupGetBits(this->event_group_); !(bits & COMMAND_STOP);
       bits = xEventGroupGetBits(this->event_group_)) {
    if (bits & COMMAND_PAUSE) {
      vTaskDelay(pdMS_TO_TICKS(DATA_TIMEOUT_MS));
      continue;
    }
    if (bits & COMMAND_RESET_BUFFER) {
      source->clear_buffered_data();
      xEventGroupClearBits(this->event_group_, COMMAND_RESET_BUFFER);
    }
    source->fill(pdMS_TO_TICKS(DATA_TIMEOUT_MS));
    // The frontend consumes at least one sample per call, so this terminates.
    while (source->available() >= sizeof(int16_t)) {
      size_t consumed = 0;
      const bool generated = this->generate_features_(reinterpret_cast<const int16_t *>(source->data()),
                                                      source->available() / sizeof(int16_t), features, &consumed);
      source->consume(consumed * sizeof(int16_t));
      if (!generated)
        continue;
      if (!this->process_features_(features)) {
        xEventGroupSetBits(this->event_group_, ERROR_INFERENCE);
        return;
      }
      if (this->window_.detect(this->probability_cutoff_)) {
        this->detected_probability_.store(this->window_.average());
        this->window_.reset();
        xEventGroupSetBits(this->event_group_, DETECTED);
        App.wake_loop_threadsafe();
      }
    }
  }
}

bool TFLiteAudio::load_streaming_model_() {
  RAMAllocator<uint8_t> allocator;
  this->variable_arena_ = allocator.allocate(VARIABLE_ARENA_SIZE);
  if (this->variable_arena_ == nullptr)
    return false;
  tflite::MicroAllocator *micro_allocator = tflite::MicroAllocator::Create(this->variable_arena_, VARIABLE_ARENA_SIZE);
  if (micro_allocator == nullptr)
    return false;
  this->set_resource_variables(tflite::MicroResourceVariables::Create(micro_allocator, MAX_RESOURCE_VARIABLES));
  if (!this->load_model())
    return false;

  tflite_micro_runtime::InferenceSession session(this);
  const TfLiteTensor *input = session.input_tensor();
  const TfLiteTensor *output = session.output_tensor();
  if (input == nullptr || output == nullptr || input->type != kTfLiteInt8 || input->dims->size != 3 ||
      input->dims->data[1] < 1 || input->dims->data[2] != static_cast<int>(FEATURE_COUNT) ||
      output->type != kTfLiteUInt8 || output->bytes != 1) {
    ESP_LOGE(TAG, "The model needs an int8 [1, slices, %zu] input and one uint8 output", FEATURE_COUNT);
    return false;
  }
  this->stride_ = input->dims->data[1];
  this->stride_step_ = 0;
  this->window_.reset();
  return true;
}

void TFLiteAudio::unload_streaming_model_() {
  // The interpreter refers to the resource variables, so it goes first. A refused unload keeps them.
  if (this->is_model_loaded() && !this->unload_model())
    return;
  this->set_resource_variables(nullptr);
  if (this->variable_arena_ != nullptr) {
    RAMAllocator<uint8_t> allocator;
    allocator.deallocate(this->variable_arena_, VARIABLE_ARENA_SIZE);
    this->variable_arena_ = nullptr;
  }
}

bool TFLiteAudio::process_features_(const int8_t *features) {
  tflite_micro_runtime::InferenceSession session(this);
  TfLiteTensor *input = session.input_tensor();
  if (input == nullptr)
    return false;
  std::memcpy(input->data.int8 + FEATURE_COUNT * this->stride_step_, features, FEATURE_COUNT);
  if (++this->stride_step_ >= this->stride_) {
    this->stride_step_ = 0;
    if (session.invoke() != kTfLiteOk)
      return false;
    this->window_.add(session.output_tensor()->data.uint8[0]);
  }
  this->window_.count_feature(this->probability_cutoff_);
  return true;
}

bool TFLiteAudio::generate_features_(const int16_t *samples, size_t count, int8_t *features, size_t *consumed) {
  const struct FrontendOutput output = FrontendProcessSamples(&this->frontend_state_, samples, count, consumed);
  if (output.size == 0)
    return false;
  for (size_t i = 0; i < output.size; i++) {
    // Matches the int8 output of the TFLite audio frontend: value * 256 / (25.6 * 26.0) - 128, in integers.
    const int32_t value = (output.values[i] * 256 + 333) / 666 + INT8_MIN;
    features[i] = static_cast<int8_t>(clamp<int32_t>(value, INT8_MIN, INT8_MAX));
  }
  return true;
}

}  // namespace esphome::tflite_audio

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
