#include "tflite_camera.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cinttypes>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::tflite_camera {

ESPHOME_LOG_TAG(TAG, "tflite_camera");

// JPEG decoding and the model's kernels both use a few KB of stack.
static constexpr uint32_t TASK_STACK_SIZE = 8192;
static constexpr UBaseType_t TASK_PRIORITY = 2;

void TFLiteCamera::setup() {
  if (this->camera_ == nullptr || this->decoder_ == nullptr) {
    this->mark_failed(LOG_STR("Camera or decoder missing"));
    return;
  }
  if (!this->task_.create(TFLiteCamera::inference_task, "tflite_camera", TASK_STACK_SIZE, this, TASK_PRIORITY, false)) {
    this->mark_failed(LOG_STR("Could not create the inference task"));
    return;
  }
  this->camera_->add_listener(this);
}

bool TFLiteCamera::wants_frame_() const {
  if (this->busy_.load(std::memory_order_acquire) || !this->runtime_->is_model_loaded())
    return false;
  // The first frame runs at once; the interval is between runs.
  return this->last_run_ms_ == 0 || App.get_loop_component_start_time() - this->last_run_ms_ >= this->min_interval_ms_;
}

// The camera captures only on request. An idle request is the camera's own, so API clients get these frames too.
void TFLiteCamera::loop() {
  if (this->wants_frame_())
    this->camera_->request_image(camera::IDLE);
}

void TFLiteCamera::dump_config() {
  ESP_LOGCONFIG(TAG, "TFLite Camera:\n  Minimum interval: %" PRIu32 " ms", this->min_interval_ms_);
  if (this->decoder_ != nullptr)
    this->decoder_->dump_config();
}

void TFLiteCamera::on_camera_image(const std::shared_ptr<camera::CameraImage> &image) {
  if (image == nullptr || !this->wants_frame_())
    return;
  this->last_run_ms_ = App.get_loop_component_start_time();
  {
    LockGuard guard(this->frame_mutex_);
    this->frame_ = image;
  }
  // Only this loop sets the flag and only the task clears it, so there is no race.
  this->busy_.store(1, std::memory_order_release);
  xTaskNotifyGive(this->task_.get_handle());
}

void TFLiteCamera::inference_task(void *param) {
  auto *self = static_cast<TFLiteCamera *>(param);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    self->process_frame_();
    self->busy_.store(0, std::memory_order_release);
  }
}

void TFLiteCamera::process_frame_() {
  std::shared_ptr<camera::CameraImage> image;
  {
    LockGuard guard(this->frame_mutex_);
    image = std::move(this->frame_);
  }
  if (image == nullptr)
    return;
  camera::CameraImageSpec spec{};
  const camera::DecoderError error = this->decoder_->decode(image->get_data_buffer(), image->get_data_length(), &spec);
  // The decoder copied the frame, so the camera gets its buffer back before the model runs.
  image.reset();
  if (error != camera::DECODER_ERROR_SUCCESS) {
    ESP_LOGW(TAG, "Frame decode failed: %s", camera::to_string(error));
    return;
  }
  camera::Buffer *buffer = this->decoder_->get_output_buffer();
  if (buffer == nullptr || buffer->get_data_buffer() == nullptr || buffer->get_data_length() == 0) {
    ESP_LOGW(TAG, "The decoded frame is empty");
    return;
  }
  // The decoded spec is the frame size after rotation, which is what the
  // pipeline must sample; a camera frame size configured at build time would
  // not match it.
  if (!this->runtime_->run(buffer->get_data_buffer(), buffer->get_data_length(), spec.width, spec.height))
    // run() logs the reason; a frame dropped while a result is pending is routine at camera rates.
    ESP_LOGD(TAG, "Inference skipped or failed");
}

}  // namespace esphome::tflite_camera

#endif  // USE_TFLITE_MICRO_HELPER
