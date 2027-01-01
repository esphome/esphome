#include "tflite_audio.h"

// ESP_PLATFORM: host tests build the runtime define without having FreeRTOS or the audio frontend.
#if defined(USE_TFLITE_MICRO_HELPER) && defined(ESP_PLATFORM)

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"

namespace esphome::tflite_audio {

ESPHOME_LOG_TAG(TAG, "tflite_audio");

static constexpr size_t VARIABLE_ARENA_SIZE = 1024;
static constexpr int MAX_RESOURCE_VARIABLES = 20;
// The slices of one input are counted in 8 bits, as by micro_wake_word.
static constexpr int MAX_SLICES = UINT8_MAX;

void TFLiteAudio::setup() {
  TFLiteMicroHelper::setup();  // checks the model data; the load is left to the task
  this->base_arena_size_ = this->get_tensor_arena_size();
  if (!this->is_failed() && !this->window_.init(this->sliding_window_size_))
    this->mark_failed(LOG_STR("No memory for the detection window"));
  if (this->is_failed())
    this->abort();  // also drops a start() from before setup, and keeps a gate closed
}

// The base setup may finish, and fail, only here.
bool TFLiteAudio::can_proceed() {
  if (!TFLiteMicroHelper::can_proceed())
    return false;
  this->setup_done_ = true;
  if (this->is_failed())
    this->abort();
  return true;
}

// Loaded here, not in setup(): on_boot may call enable() or disable() before setup().
void TFLiteAudio::set_preference_key(uint32_t key) {
  this->preference_ = global_preferences->make_preference<bool>(key);
  bool enabled;
  if (this->preference_.load(&enabled))
    this->enabled_ = enabled;
}

void TFLiteAudio::set_enabled_(bool enabled) {
  if (this->enabled_.exchange(enabled) != enabled && !this->preference_.save(&enabled)) {
    ESP_LOGW(TAG, "'%s': could not save the enabled state", this->wake_word_);
  }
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
  if (this->inference_interval_ > 0) {
    ESP_LOGCONFIG(TAG, "  Inference interval: %u slices", this->inference_interval_);
  }
  if (this->gate_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Gated by: %s", this->gate_->get_wake_word());
  }
}

// Also called before setup(), from on_boot: loop() acts on the request once the component is set up.
void TFLiteAudio::start() {
  if (this->is_failed() || this->engine_->is_failed()) {
    ESP_LOGW(TAG, "'%s' can't start, the component failed", this->wake_word_);
    this->failed_ = true;  // a gate must stay closed, and has_failed() tells the caller
    return;
  }
  if (this->state_ == State::STATE_FAILED)
    this->apply_failure_();  // an earlier failure must not override this request
  this->failed_ = false;
  this->wanted_ = true;
}

// The base loop() delivers on_result, which this component does not offer, and then disables itself.
void TFLiteAudio::loop() {
  if (this->state_ == State::STATE_FAILED) {
    this->apply_failure_();
  } else if (this->state_ == State::STATE_DETECTING && this->status_has_warning()) {
    this->status_clear_warning();
  }

  if (this->blocked_.exchange(false)) {
    if (this->gate_ != nullptr && this->gate_->has_failed()) {
      ESP_LOGD(TAG, "Model predicts '%s', but the voice activity model failed, so nothing passes", this->wake_word_);
    } else {
      ESP_LOGD(TAG, "Model predicts '%s', but the voice activity model doesn't", this->wake_word_);
    }
  }
  if (this->detected_.exchange(false) && this->should_listen_()) {
    const uint8_t average = this->detected_probability_;
    const uint8_t maximum = this->detected_maximum_;
    ESP_LOGD(TAG, "Detected '%s' with sliding average probability %.2f and max probability %.2f", this->wake_word_,
             average / 255.0f, maximum / 255.0f);
    if (this->stop_after_detection_)
      this->stop();
    // After stop(), so an automation can call start() again.
    this->wake_word_detected_trigger_.trigger(StringRef(this->wake_word_));
    this->detection_callback_.call(average, maximum);
  }

  // An engine that failed after start() runs no task for anyone.
  if (this->engine_->is_failed() && this->wanted_) {
    ESP_LOGE(TAG, "'%s' stopped: the audio engine failed", this->wake_word_);
    this->abort();  // as a refused start(), so a gate stays closed
  }

  // The engine sees this and brings up its task. Not before setup is done: a model file may still be awaited.
  if (this->setup_done_ && this->should_listen_() && this->state_ == State::STATE_STOPPED)
    this->state_ = State::STATE_STARTING;
}

bool TFLiteAudio::service(bool paused, bool *loaded) {
  const State state = this->state_;
  if (state == State::STATE_STOPPED || state == State::STATE_FAILED)
    return false;
  if (!this->should_listen_()) {
    // A refused unload keeps the state, so that the next cycle retries it and the model is not reported gone.
    if (!this->unload_streaming_model_())
      return true;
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
  this->above_cutoff_ = this->window_.exceeds(this->probability_cutoff_);
}

void TFLiteAudio::check_detection() {
  if (this->state_ != State::STATE_DETECTING || !this->should_listen_())
    return;
  if (this->gate_only_ || !this->window_.detect(this->probability_cutoff_))
    return;
  if (this->gate_ != nullptr && !this->gate_->gate_open_()) {
    // The window is kept, so the next probability tries again, as in micro_wake_word.
    this->blocked_ = true;
    App.wake_loop_threadsafe();
    return;
  }
  this->detected_probability_ = this->window_.average();
  this->detected_maximum_ = this->window_.maximum();
  this->window_.reset();
  this->detected_ = true;
  App.wake_loop_threadsafe();
}

void TFLiteAudio::fail_(Error error) {
  if (!this->unload_streaming_model_()) {
    // The task stops after a failure, so the next start() retries the unload.
    ESP_LOGW(TAG, "'%s': the failed model stays in memory until the next start", this->wake_word_);
  }
  this->error_ = error;
  // The main loop applies it, so that it cannot interleave with a start().
  this->state_ = State::STATE_FAILED;
  App.wake_loop_threadsafe();
}

void TFLiteAudio::apply_failure_() {
  const LogString *reason =
      this->error_ == Error::ERROR_MODEL ? LOG_STR("could not load the model") : LOG_STR("inference failed");
  ESP_LOGE(TAG, "'%s' stopped: %s", this->wake_word_, LOG_STR_ARG(reason));
  this->status_set_warning(reason);
  this->abort();  // until the next start()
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

bool TFLiteAudio::load_stateful_model_() {
  // The runtime takes a stateful model's arena size as it is, so larger sizes are tried before giving up.
  const size_t size = this->base_arena_size_;
  for (const size_t arena_size : {size, size + size / 2, size * 2}) {
    if (arena_size < this->proven_arena_size_)
      continue;                        // known to be too small
    if (!this->create_variables_()) {  // no tensor arena would help
      ESP_LOGE(TAG, "'%s': could not set up the resource variables", this->wake_word_);
      break;
    }
    if (arena_size != size && arena_size != this->proven_arena_size_) {
      ESP_LOGW(TAG, "'%s': load failed (arena too small or memory short), retrying with a tensor arena of %zu bytes",
               this->wake_word_, arena_size);
    }
    this->set_tensor_arena_size(arena_size);
    if (this->load_model()) {
      this->proven_arena_size_ = arena_size;
      return true;
    }
    if (!this->unload_streaming_model_())  // the next attempt needs fresh resource variables
      break;                               // a refused unload keeps them, and load_streaming_model_() retries it
  }
  return false;
}

bool TFLiteAudio::load_streaming_model_() {
  this->unload_streaming_model_();  // retries an unload that was refused
  if (this->is_model_loaded() || this->variable_arena_ != nullptr) {
    ESP_LOGE(TAG, "'%s': the previous session is still loaded", this->wake_word_);
    return false;
  }
  // A model run on an interval has no state, so the runtime sizes its arena.
  if (!(this->inference_interval_ > 0 ? this->load_model() : this->load_stateful_model_()))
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
    ESP_LOGE(TAG, "The output is not quantized as a probability (scale %f, zero point %d)", output->params.scale,
             static_cast<int>(output->params.zero_point));
    return false;
  }
  if (!this->input_.init(input->dims->data[1], FEATURE_COUNT, this->inference_interval_)) {
    ESP_LOGE(TAG, "Could not allocate the model's input window");
    return false;
  }
  this->window_.reset();
  this->above_cutoff_ = false;
  return true;
}

bool TFLiteAudio::unload_streaming_model_() {
  // The interpreter refers to the resource variables, so it goes first. A refused unload keeps them.
  if (this->is_model_loaded() && !this->unload_model()) {
    ESP_LOGW(TAG, "'%s': the model could not be unloaded", this->wake_word_);
    return false;
  }
  this->set_resource_variables(nullptr);
  this->detected_ = false;  // a detection of this session must not stop the next one
  this->variable_arena_.reset();
  this->input_.release();
  this->above_cutoff_ = false;
  return true;
}

bool TFLiteAudio::invoke_on_(const int8_t *features) {
  tflite_micro_runtime::InferenceSession session(this);
  TfLiteTensor *input = session.input_tensor();
  if (input == nullptr)
    return false;
  if (this->input_.add(input->data.int8, features)) {
    if (session.invoke() != kTfLiteOk)
      return false;
    const TfLiteTensor *output = session.output_tensor();
    if (output == nullptr)
      return false;
    this->window_.add(this->output_int8_ ? class_probability(output->data.int8, this->output_index_)
                                         : class_probability(output->data.uint8, this->output_index_));
  }
  this->window_.count_feature(this->probability_cutoff_);
  return true;
}

}  // namespace esphome::tflite_audio

#endif  // USE_TFLITE_MICRO_HELPER && ESP_PLATFORM
