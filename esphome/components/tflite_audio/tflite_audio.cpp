#include "tflite_audio.h"

// ESP_PLATFORM: host tests build the runtime define without having FreeRTOS or the audio frontend.
#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cmath>
#include <cstring>

#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"

namespace esphome::tflite_audio {

ESPHOME_LOG_TAG(TAG, "tflite_audio");

static constexpr size_t VARIABLE_ARENA_SIZE = 1024;
static constexpr int MAX_RESOURCE_VARIABLES = 20;
// The slices of one input are counted in 8 bits, as by micro_wake_word.
static constexpr int MAX_SLICES = UINT8_MAX;

/// Whether an 8-bit output is quantized as a probability: the raw value, offset by the lowest one of its type,
/// counts 256ths. The softmax and sigmoid kernels produce this.
static bool is_probability_quantization(bool is_int8, float scale, int zero_point) {
  return std::fabs(scale - 1.0f / 256.0f) < 1e-6f && zero_point == (is_int8 ? INT8_MIN : 0);
}

void TFLiteAudio::setup() {
  TFLiteMicroHelper::setup();  // checks the model data; the load is left to the task
  this->base_arena_size_ = this->get_tensor_arena_size();
  if (!this->is_failed())
    this->window_.init(this->sliding_window_size_);
}

// Loaded here, not in setup(): on_boot may call enable() or disable() before setup().
void TFLiteAudio::set_preference_key(uint32_t key) {
  this->preference_ = global_preferences->make_preference<bool>(key);
  bool enabled;
  if (this->preference_.load(&enabled))
    this->enabled_ = enabled;
}

void TFLiteAudio::set_enabled_(bool enabled) {
  if (this->enabled_.exchange(enabled) != enabled && !this->preference_.save(&enabled))
    ESP_LOGW(TAG, "'%s': could not save the enabled state", this->wake_word_);
}

void TFLiteAudio::dump_config() {
  TFLiteMicroHelper::dump_config();
  ESP_LOGCONFIG(TAG,
                "TFLite Audio model:\n"
                "  Wake word: %s\n"
                "  Probability cutoff: %.2f\n"
                "  Sliding window size: %zu\n"
                "  Output index: %u\n"
                "  Enabled: %s",
                this->wake_word_, this->probability_cutoff_ / 255.0f, this->sliding_window_size_, this->output_index_,
                YESNO(this->enabled_.load()));
  if (this->inference_interval_ > 0)
    ESP_LOGCONFIG(TAG, "  Inference interval: %u slices", this->inference_interval_);
}

// Also called before setup(), from on_boot: loop() acts on the request once the component is set up.
void TFLiteAudio::start() {
  if (this->is_failed() || this->engine_->is_failed()) {
    ESP_LOGW(TAG, "'%s' can't start, the component failed", this->wake_word_);
    return;
  }
  this->wanted_ = true;
}

// The base loop() delivers on_result, which this component does not offer, and then disables itself.
void TFLiteAudio::loop() {
  const Error error = this->error_.exchange(Error::ERROR_NONE);
  if (error != Error::ERROR_NONE) {
    ESP_LOGE(
        TAG, "'%s' stopped: %s", this->wake_word_,
        LOG_STR_ARG(error == Error::ERROR_MODEL ? LOG_STR("could not load the model") : LOG_STR("inference failed")));
  }

  if (this->detected_.exchange(false) && this->should_listen_()) {
    ESP_LOGD(TAG, "Detected '%s' with an average probability of %.2f", this->wake_word_,
             this->detected_probability_.load() / 255.0f);
    if (this->stop_after_detection_)
      this->stop();
    // After stop(), so an automation can call start() again.
    this->wake_word_detected_trigger_.trigger(StringRef(this->wake_word_));
  }

  // An engine that failed after start() runs no task for anyone.
  if (this->engine_->is_failed())
    this->wanted_ = false;

  // The engine sees this and brings up its task.
  if (this->should_listen_() && this->state_ == State::STATE_STOPPED)
    this->state_ = State::STATE_STARTING;
}

bool TFLiteAudio::service(bool paused, bool *loaded) {
  const State state = this->state_;
  if (state == State::STATE_STOPPED)
    return false;
  if (!this->should_listen_()) {
    this->unload_streaming_model_();
    this->state_ = State::STATE_STOPPED;
    return false;
  }
  if (state == State::STATE_STARTING && !paused) {
    if (!this->load_streaming_model_()) {
      this->fail_(Error::ERROR_MODEL);
      return false;
    }
    this->state_ = State::STATE_DETECTING;
    *loaded = true;
  }
  return true;
}

void TFLiteAudio::process_features(const int8_t *features) {
  if (this->state_ != State::STATE_DETECTING || !this->should_listen_())
    return;
  if (!this->invoke_on_(features)) {
    this->fail_(Error::ERROR_INFERENCE);
    return;
  }
  if (this->window_.detect(this->probability_cutoff_)) {
    this->detected_probability_ = this->window_.average();
    this->window_.reset();
    this->detected_ = true;
    App.wake_loop_threadsafe();
  }
}

void TFLiteAudio::fail_(Error error) {
  this->unload_streaming_model_();
  this->wanted_ = false;  // until the next start()
  this->error_ = error;
  this->state_ = State::STATE_STOPPED;
  App.wake_loop_threadsafe();
}

bool TFLiteAudio::create_variables_() {
  this->variable_arena_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(VARIABLE_ARENA_SIZE);
  if (this->variable_arena_ == nullptr)
    return false;
  tflite::MicroAllocator *micro_allocator =
      tflite::MicroAllocator::Create(this->variable_arena_.get(), VARIABLE_ARENA_SIZE);
  if (micro_allocator == nullptr)
    return false;
  auto *variables = tflite::MicroResourceVariables::Create(micro_allocator, MAX_RESOURCE_VARIABLES);
  this->set_resource_variables(variables);
  return variables != nullptr;
}

bool TFLiteAudio::load_streaming_model_() {
  // The runtime takes a stateful model's arena size as it is, so larger sizes are tried before giving up.
  const size_t size = this->base_arena_size_;
  bool loaded = false;
  this->unload_streaming_model_();  // retries an unload that was refused
  if (this->variable_arena_ != nullptr) {
    ESP_LOGE(TAG, "'%s': the previous session is still loaded", this->wake_word_);
    return false;
  }
  for (const size_t arena_size : {size, size + size / 2, size * 2}) {
    if (!this->create_variables_()) {  // no tensor arena would help
      ESP_LOGE(TAG, "'%s': could not set up the resource variables", this->wake_word_);
      break;
    }
    if (arena_size != size) {
      ESP_LOGW(TAG, "'%s': load failed, retrying with a tensor arena of %zu bytes", this->wake_word_, arena_size);
    }
    this->set_tensor_arena_size(arena_size);
    loaded = this->load_model();
    if (loaded)
      break;
    this->unload_streaming_model_();  // the next attempt needs fresh resource variables
  }
  if (!loaded)
    return false;

  tflite_micro_runtime::InferenceSession session(this);
  const TfLiteTensor *input = session.input_tensor();
  const TfLiteTensor *output = session.output_tensor();
  if (input == nullptr || output == nullptr || input->type != kTfLiteInt8 || input->dims->size != 3 ||
      input->dims->data[1] < 1 || input->dims->data[1] > MAX_SLICES ||
      input->dims->data[2] != static_cast<int>(FEATURE_COUNT)) {
    ESP_LOGE(TAG, "The model needs an int8 [1, 1-%d slices, %zu] input", MAX_SLICES, FEATURE_COUNT);
    return false;
  }
  if ((output->type != kTfLiteUInt8 && output->type != kTfLiteInt8) || output->dims->size != 2 ||
      output->dims->data[0] != 1 || output->dims->data[1] <= this->output_index_) {
    ESP_LOGE(TAG, "The model needs a uint8 or int8 [1, N] output with a class %u", this->output_index_);
    return false;
  }
  this->output_int8_ = output->type == kTfLiteInt8;
  if (!is_probability_quantization(this->output_int8_, output->params.scale, output->params.zero_point)) {
    ESP_LOGW(TAG, "The output is not quantized as a probability (scale %f, zero point %d), so detection is unreliable",
             output->params.scale, static_cast<int>(output->params.zero_point));
  }
  this->stride_ = input->dims->data[1];
  this->stride_step_ = 0;
  this->window_slices_ = 0;
  this->slices_since_inference_ = 0;
  this->input_window_.reset();
  if (this->inference_interval_ > 0) {
    this->input_window_ = RAMAllocator<int8_t>().make_unique_array_for_overwrite(this->stride_ * FEATURE_COUNT);
    if (this->input_window_ == nullptr) {
      ESP_LOGE(TAG, "Could not allocate the model's input window");
      return false;
    }
  }
  this->window_.reset();
  return true;
}

void TFLiteAudio::unload_streaming_model_() {
  // The interpreter refers to the resource variables, so it goes first. A refused unload keeps them.
  if (this->is_model_loaded() && !this->unload_model()) {
    ESP_LOGW(TAG, "'%s': the model could not be unloaded", this->wake_word_);
    return;
  }
  this->set_resource_variables(nullptr);
  this->detected_ = false;  // a detection of this session must not stop the next one
  this->variable_arena_.reset();
  this->input_window_.reset();
}

bool TFLiteAudio::invoke_on_(const int8_t *features) {
  tflite_micro_runtime::InferenceSession session(this);
  TfLiteTensor *input = session.input_tensor();
  if (input == nullptr)
    return false;
  if (this->add_features_(input->data.int8, features)) {
    if (session.invoke() != kTfLiteOk)
      return false;
    const TfLiteTensor *output = session.output_tensor();
    // An int8 probability has the same 1/256 scale as a uint8 one, offset by its zero point of -128.
    this->window_.add(this->output_int8_ ? static_cast<uint8_t>(output->data.int8[this->output_index_] - INT8_MIN)
                                         : output->data.uint8[this->output_index_]);
  }
  this->window_.count_feature(this->probability_cutoff_);
  return true;
}

bool TFLiteAudio::add_features_(int8_t *input, const int8_t *features) {
  if (this->input_window_ == nullptr) {
    // Slices fill the input in order, and the model runs once per full stride.
    std::memcpy(input + FEATURE_COUNT * this->stride_step_, features, FEATURE_COUNT);
    if (++this->stride_step_ < this->stride_)
      return false;
    this->stride_step_ = 0;
    return true;
  }
  // Drop the oldest slice and append the new one.
  const size_t kept = (this->stride_ - 1) * FEATURE_COUNT;
  std::memmove(this->input_window_.get(), this->input_window_.get() + FEATURE_COUNT, kept);
  std::memcpy(this->input_window_.get() + kept, features, FEATURE_COUNT);
  if (this->window_slices_ < this->stride_)
    this->window_slices_++;
  if (this->slices_since_inference_ < this->inference_interval_)
    this->slices_since_inference_++;
  if (this->window_slices_ < this->stride_ || this->slices_since_inference_ < this->inference_interval_)
    return false;
  this->slices_since_inference_ = 0;
  std::memcpy(input, this->input_window_.get(), kept + FEATURE_COUNT);
  return true;
}

}  // namespace esphome::tflite_audio

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
