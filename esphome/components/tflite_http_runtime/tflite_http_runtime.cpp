#include "tflite_http_runtime.h"

#if defined(USE_TFLITE_MICRO_HELPER) && defined(USE_TFLITE_MODEL_DOWNLOAD)

#include <algorithm>
#include <cinttypes>
#include <esp_heap_caps.h>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::tflite_http_runtime {

ESPHOME_LOG_TAG(TAG, "tflite_http_runtime");

// The TLS handshake and the model's kernels both use several KB of stack.
static constexpr uint32_t TASK_STACK_SIZE = 10240;
// As the main loop, so that an inference shares a single-core chip with it.
static constexpr UBaseType_t TASK_PRIORITY = 1;

bool TFLiteHttpRuntime::Outputs::decode(TfLiteTensor *const *outputs, size_t count) {
  this->count = std::min(count, MAX_OUTPUTS);
  std::copy_n(outputs, this->count, this->tensors.begin());
  return this->decoder == nullptr || this->decoder->decode(outputs, count);
}

TFLiteHttpRuntime::TFLiteHttpRuntime(http_request::HttpRequestComponent *http_request, const char *url, uint32_t crc32,
                                     size_t arena_size_seed)
    : http_request_(http_request), url_(url), crc32_(crc32) {
  this->runtime_.set_tensor_arena_size(arena_size_seed);
  this->runtime_.set_output_decoder(&this->outputs_);
}

void TFLiteHttpRuntime::setup() {
  // An on_boot automation may have started a run already.
  if (!this->is_running())
    this->disable_loop();
}

void TFLiteHttpRuntime::dump_config() {
  ESP_LOGCONFIG(TAG,
                "TFLite HTTP Runtime:\n"
                "  URL: " LOG_SECRET("%s"),
                this->url_);
}

bool TFLiteHttpRuntime::run(ModelListener *listener) {
  if (this->is_running()) {
    ESP_LOGW(TAG, "A run is already in progress");
    return false;
  }
  this->listener_ = listener;
  this->succeeded_ = false;
  this->phase_.store(Phase::PHASE_LOADING, std::memory_order_release);
  if (!this->task_.create(TFLiteHttpRuntime::task, "tflite_http", TASK_STACK_SIZE, this, TASK_PRIORITY, false)) {
    ESP_LOGE(TAG, "Could not create the task");
    this->phase_.store(Phase::PHASE_IDLE, std::memory_order_release);
    return false;
  }
  this->enable_loop();
  return true;
}

void TFLiteHttpRuntime::loop() {
  switch (this->phase_.load(std::memory_order_acquire)) {
    case Phase::PHASE_INPUT:
      this->request_input_();
      break;

    case Phase::PHASE_RESULT:
      this->result_callback_.call();
      if (this->listener_->on_model_result()) {
        this->request_input_();
      } else {
        this->succeeded_ = true;
        this->phase_.store(Phase::PHASE_ENDED, std::memory_order_release);
      }
      break;

    case Phase::PHASE_ENDED:
      if (!this->free_memory_())
        break;
      this->disable_loop();
      // Logged while still ENDED: a logger automation could otherwise start a run before the listener is told.
      ESP_LOGD(TAG, "Memory freed; %zu bytes of PSRAM free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
      this->phase_.store(Phase::PHASE_IDLE, std::memory_order_release);
      // Last, so that the listener can start the next run.
      this->listener_->on_model_end(this->succeeded_);
      break;

    case Phase::PHASE_IDLE:
    case Phase::PHASE_LOADING:
    case Phase::PHASE_INVOKING:
      break;
  }
}

void TFLiteHttpRuntime::request_input_() {
  this->outputs_.reset();
  this->input_ = this->listener_->get_model_input();
  if (this->input_.empty()) {
    // Also how a stopped action ends its run, so this is not necessarily an error.
    ESP_LOGW(TAG, "Got no input, ending the run");
    this->phase_.store(Phase::PHASE_ENDED, std::memory_order_release);
    return;
  }
  this->phase_.store(Phase::PHASE_INVOKING, std::memory_order_release);
  xTaskNotifyGive(this->task_.get_handle());
}

bool TFLiteHttpRuntime::free_memory_() {
  // Deleted first, so that nothing uses the model. False while it is still being switched out on the other core.
  if (this->task_.is_created() && !this->task_.deallocate())
    return false;
  if (!this->runtime_.unload_model()) {
    this->status_set_warning(LOG_STR("Could not free the model, retrying"));  // logged once
    return false;
  }
  this->status_clear_warning();
  this->runtime_.set_model(nullptr, 0, 0);
  this->model_.reset();
  this->outputs_.reset();
  this->input_ = {};
  return true;
}

void TFLiteHttpRuntime::task(void *param) {
  auto *self = static_cast<TFLiteHttpRuntime *>(param);
  self->execute_();
  self->hand_over_(Phase::PHASE_ENDED);
  // The main loop deletes the task.
  while (true)
    vTaskSuspend(nullptr);
}

void TFLiteHttpRuntime::hand_over_(Phase phase) {
  this->phase_.store(phase, std::memory_order_release);
  App.wake_loop_threadsafe();  // the loop may be sleeping for its whole interval
}

void TFLiteHttpRuntime::execute_() {
  if (!this->load_())
    return;
  this->hand_over_(Phase::PHASE_INPUT);
  while (true) {
    // The main loop deletes the task here at the end of a run, so nothing on this stack may own memory.
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const uint32_t start = millis();
    if (!this->runtime_.run(this->input_.data(), this->input_.size()))
      return;  // the reason is already logged
    // The low mark covers the download and the load too, as they ran on this task.
    ESP_LOGD(TAG, "Inference took %" PRIu32 " ms; at least %u of %" PRIu32 " bytes of stack were free",
             millis() - start, static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)), TASK_STACK_SIZE);
    this->hand_over_(Phase::PHASE_RESULT);
  }
}

bool TFLiteHttpRuntime::load_() {
  const uint32_t start = millis();
  if (!this->model_.download(this->http_request_, this->url_))
    return false;
  ESP_LOGD(TAG, "Downloaded %zu bytes in %" PRIu32 " ms", this->model_.size(), millis() - start);
  // The runtime checks the CRC32, then measures the arena and allocates it.
  return this->runtime_.set_model(this->model_.data(), this->model_.size(), this->crc32_) &&
         this->runtime_.load_model();
}

}  // namespace esphome::tflite_http_runtime

#endif  // USE_TFLITE_MICRO_HELPER && USE_TFLITE_MODEL_DOWNLOAD
