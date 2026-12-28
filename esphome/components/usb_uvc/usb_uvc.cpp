#include "usb_uvc.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <cinttypes>

#include <esp_heap_caps.h>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::usb_uvc {

ESPHOME_LOG_TAG(TAG, "usb_uvc");

static constexpr uint32_t DRIVER_TASK_STACK_SIZE = 4096;
static constexpr unsigned DRIVER_TASK_PRIORITY = 5;
static constexpr uint32_t WORKER_TASK_STACK_SIZE = 4096;
static constexpr UBaseType_t WORKER_TASK_PRIORITY = 4;
// The device is connected already, so the driver need not wait for it
static constexpr int STREAM_OPEN_TIMEOUT_MS = 0;
static constexpr uint32_t OPEN_RETRY_MS = 2000;
static constexpr uint8_t MAX_OPEN_ATTEMPTS = 3;
static constexpr int NUMBER_OF_URBS = 3;
static constexpr size_t MAX_LOGGED_FORMATS = 24;
// A webcam for face recognition is two cameras in one device: color and infrared, in any order
static constexpr uint8_t MAX_CAMERAS_PER_DEVICE = 4;
static constexpr uint32_t STATS_INTERVAL_MS = 10000;

static const LogString *format_name(enum uvc_host_stream_format format) {
  switch (format) {
    case UVC_VS_FORMAT_MJPEG:
      return LOG_STR("MJPEG");
    case UVC_VS_FORMAT_YUY2:
      return LOG_STR("YUY2");
    case UVC_VS_FORMAT_H264:
      return LOG_STR("H264");
    case UVC_VS_FORMAT_H265:
      return LOG_STR("H265");
    case UVC_VS_FORMAT_NV12:
      return LOG_STR("NV12");
    default:
      return LOG_STR("other");
  }
}

void UVCCamera::setup() {
  this->reusable_image_ = std::make_shared<UVCImage>();
  this->frame_queue_ = xQueueCreate(1, sizeof(uvc_host_frame_t *));
  if (this->frame_queue_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to create the frame queue"));
    return;
  }
  // Used by the worker only; allocated once, so that connects and retries do not use the heap
  this->formats_ = RAMAllocator<uvc_host_frame_info_t>(RAMAllocator<uvc_host_frame_info_t>::ALLOC_EXTERNAL)
                       .allocate(MAX_LOGGED_FORMATS);
  if (this->formats_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to allocate the format list"));
    return;
  }
  // Opening and closing a stream are control transfers that take up to seconds, so they run off the main loop
  if (!this->worker_.create(&UVCCamera::worker_task, "usb_uvc", WORKER_TASK_STACK_SIZE, this, WORKER_TASK_PRIORITY,
                            false)) {
    this->mark_failed(LOG_STR("Failed to create the worker task"));
    return;
  }
  uvc_host_driver_config_t config{};
  config.driver_task_stack_size = DRIVER_TASK_STACK_SIZE;
  config.driver_task_priority = DRIVER_TASK_PRIORITY;
  config.xCoreID = 0;
  config.create_background_task = true;
  config.event_cb = &UVCCamera::driver_event_cb;
  config.user_ctx = this;
  esp_err_t err = uvc_host_install(&config);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "uvc_host_install failed: %s", esp_err_to_name(err));
    this->mark_failed(LOG_STR("Failed to install the UVC driver"));
    // The worker only waits for a camera, and none will come
    if (this->worker_.deallocate()) {
      vQueueDelete(this->frame_queue_);
      this->frame_queue_ = nullptr;
    }
    return;
  }
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  this->set_interval(STATS_INTERVAL_MS, [this]() { this->log_stats_(); });
#endif
}

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
void UVCCamera::log_stats_() {
  const uint32_t frames = this->frames_published_ - this->stats_frames_;
  ESP_LOGV(TAG,
           "Last %" PRIu32 " s: %" PRIu32 " frames, average %" PRIu32 " bytes; since boot %" PRIu32
           " transfer errors, %" PRIu32 " overflows, %" PRIu32 " underflows",
           STATS_INTERVAL_MS / 1000, frames, frames != 0 ? (this->bytes_published_ - this->stats_bytes_) / frames : 0,
           this->transfer_errors_.load(), this->overflows_.load(), this->underflows_.load());
  this->stats_frames_ = this->frames_published_;
  this->stats_bytes_ = this->bytes_published_;
}
#endif

void UVCCamera::dump_config() {
  ESP_LOGCONFIG(TAG,
                "USB camera '%s':\n"
                "  Device: %04X:%04X (0000 is any)\n"
                "  Format: MJPEG %ux%u at %u fps\n"
                "  Frame buffers: %u",
                LOG_STR_ARG(this->get_log_name()), this->vid_, this->pid_, this->width_, this->height_,
                this->framerate_, this->frame_buffers_);
}

// Driver task: only record the camera; the worker opens the stream
void UVCCamera::driver_event_cb(const uvc_host_driver_event_data_t *event, void *ctx) {
  auto *self = static_cast<UVCCamera *>(ctx);
  // One event for each camera in the device; the worker goes through them itself
  if (event->type != UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED || event->device_connected.uvc_stream_index != 0)
    return;
  const uint8_t address = event->device_connected.dev_addr;
  self->connected_addresses_[address / 32].fetch_or(1UL << (address % 32));
  xTaskNotifyGive(self->worker_.get_handle());
}

void UVCCamera::stream_event_cb(const uvc_host_stream_event_data_t *event, void *ctx) {
  auto *self = static_cast<UVCCamera *>(ctx);
  switch (event->type) {
    case UVC_HOST_TRANSFER_ERROR:
      self->transfer_errors_++;
      break;
    case UVC_HOST_DEVICE_DISCONNECTED:
      self->disconnected_.store(true);
      App.wake_loop_threadsafe();
      break;
    case UVC_HOST_FRAME_BUFFER_OVERFLOW:
      self->overflows_++;
      break;
    case UVC_HOST_FRAME_BUFFER_UNDERFLOW:
      self->underflows_++;
      break;
    default:
      break;
  }
}

// Driver task: keep a frame only when the main loop asked for one; the others go straight back to the driver
bool UVCCamera::frame_cb(const uvc_host_frame_t *frame, void *ctx) {
  auto *self = static_cast<UVCCamera *>(ctx);
  if (!self->frame_wanted_.load() || frame->data_len == 0)
    return true;
  auto *held = const_cast<uvc_host_frame_t *>(frame);
  if (xQueueSend(self->frame_queue_, &held, 0) != pdTRUE)
    return true;
  self->frame_wanted_.store(false);
  App.wake_loop_threadsafe();
  return false;
}

uint8_t UVCCamera::take_connected_address_() {
  for (size_t i = 0; i < this->connected_addresses_.size(); i++) {
    const uint32_t bits = this->connected_addresses_[i].load();
    if (bits == 0)
      continue;
    const uint8_t bit = __builtin_ctz(bits);
    this->connected_addresses_[i].fetch_and(~(1UL << bit));
    return i * 32 + bit;
  }
  return 0;
}

void UVCCamera::worker_task(void *param) {
  auto *self = static_cast<UVCCamera *>(param);
  while (true) {
    if (self->state_.load() == StreamState::STREAM_STATE_CLOSING) {
      self->close_stream_();
      self->state_.store(StreamState::STREAM_STATE_IDLE);
    }
#ifdef USE_USB_UVC_CONTROLS
    if (self->state_.load() == StreamState::STREAM_STATE_STREAMING)
      self->write_controls_();
#endif
    // The other cameras stay marked while one streams, and are tried when it is gone
    const bool idle = self->state_.load() == StreamState::STREAM_STATE_IDLE;
    const uint8_t address = idle ? self->take_connected_address_() : 0;
    if (address != 0) {
      for (uint8_t attempt = 1; self->open_stream_(address) && attempt < MAX_OPEN_ATTEMPTS; attempt++)
        vTaskDelay(pdMS_TO_TICKS(OPEN_RETRY_MS));
      continue;
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  }
}

bool UVCCamera::log_formats_(uint8_t address, uint8_t index) {
  size_t size = MAX_LOGGED_FORMATS;
  if (uvc_host_get_frame_list(address, index, reinterpret_cast<uvc_host_frame_info_t(*)[]>(this->formats_), &size) !=
      ESP_OK)
    return false;
  ESP_LOGD(TAG, "Camera %u at address %u, formats:", index, address);
  for (size_t i = 0; i < size; i++) {
    const auto &f = this->formats_[i];
    ESP_LOGD(TAG, "  %s %ux%u, default %.1f fps", LOG_STR_ARG(format_name(f.format)), f.h_res, f.v_res,
             f.default_interval != 0 ? 10000000.0f / static_cast<float>(f.default_interval) : 0.0f);
  }
  return true;
}

// Worker task
bool UVCCamera::open_stream_(uint8_t address) {
  this->state_.store(StreamState::STREAM_STATE_OPENING);
  this->disconnected_.store(false);
  uvc_host_stream_config_t config{};
  config.event_cb = &UVCCamera::stream_event_cb;
  config.frame_cb = &UVCCamera::frame_cb;
  config.user_ctx = this;
  config.usb.dev_addr = address;
  config.usb.vid = this->vid_;
  config.usb.pid = this->pid_;
  config.vs_format.h_res = this->width_;
  config.vs_format.v_res = this->height_;
  config.vs_format.fps = this->framerate_;
  config.vs_format.format = UVC_VS_FORMAT_MJPEG;
  config.advanced.number_of_frame_buffers = this->frame_buffers_;
  // 0 takes the frame size the camera reports for the format
  config.advanced.frame_size = 0;
  config.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  config.advanced.number_of_urbs = NUMBER_OF_URBS;
  config.advanced.urb_size = 0;

  uvc_host_stream_hdl_t stream = nullptr;
  esp_err_t err = ESP_ERR_NOT_FOUND;
  uint8_t index = 0;
  for (; index < MAX_CAMERAS_PER_DEVICE; index++) {
    if (!this->log_formats_(address, index))
      break;
    config.usb.uvc_stream_index = index;
    err = uvc_host_stream_open(&config, STREAM_OPEN_TIMEOUT_MS, &stream);
    if (err != ESP_ERR_NOT_FOUND)
      break;
  }
  if (err != ESP_OK) {
    this->open_error_.store(err);
    this->state_.store(StreamState::STREAM_STATE_IDLE);
    this->enable_loop_soon_any_context();
    // The camera is gone, is not the configured one, or does not have the format
    return err != ESP_ERR_NOT_FOUND;
  }
  err = uvc_host_stream_start(stream);
  if (err != ESP_OK) {
    uvc_host_stream_close(stream);
    this->open_error_.store(err);
    this->state_.store(StreamState::STREAM_STATE_IDLE);
    this->enable_loop_soon_any_context();
    return true;
  }
  this->stream_ = stream;
#ifdef USE_USB_UVC_CONTROLS
  this->connect_controls_(address, index);
#endif
  this->state_.store(StreamState::STREAM_STATE_STREAMING);
  ESP_LOGI(TAG, "Streaming MJPEG %ux%u at %u fps from camera %u at address %u", this->width_, this->height_,
           this->framerate_, index, address);
  this->enable_loop_soon_any_context();
  return false;
}

// Worker task; the main loop holds no frame
void UVCCamera::close_stream_() {
  const esp_err_t err = uvc_host_stream_close(this->stream_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Closing the stream failed: %s", esp_err_to_name(err));
  }
  this->stream_ = nullptr;
  ESP_LOGI(TAG, "Camera disconnected; %" PRIu32 " frames sent, %" PRIu32 " transfer errors", this->frames_published_,
           this->transfer_errors_.load());
}

void UVCCamera::release_image_() {
  uvc_host_frame_return(this->stream_, this->current_image_->get_frame());
  this->current_image_.reset();
}

void UVCCamera::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  const StreamState state = this->state_.load();
  if (state != StreamState::STREAM_STATE_STREAMING) {
    // Logged here: the list of formats can fill the buffer for logs of other tasks, and the error would be dropped
    const esp_err_t err = this->open_error_.exchange(ESP_OK);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Opening MJPEG %ux%u at %u fps failed: %s", this->width_, this->height_, this->framerate_,
               esp_err_to_name(err));
      this->status_set_warning();
    }
    // The worker enables the loop again after opening a stream
    this->disable_loop();
    return;
  }

#ifdef USE_USB_UVC_CONTROLS
  this->publish_controls_();
#endif

  // Hand the frame back once every reader has released it
  if (this->current_image_ && this->current_image_.use_count() == 2)
    this->release_image_();

  if (this->disconnected_.load()) {
    if (this->current_image_)
      return;
    // The driver does not close a stream that has a frame out
    this->frame_wanted_.store(false);
    // Asked for but not received: ask again once the camera is back. Streams keep asking by themselves.
    this->single_requesters_ |= this->pending_single_requesters_;
    this->pending_single_requesters_ = 0;
    this->pending_requesters_ = 0;
    uvc_host_frame_t *frame;
    if (xQueueReceive(this->frame_queue_, &frame, 0) == pdTRUE)
      uvc_host_frame_return(this->stream_, frame);
    this->state_.store(StreamState::STREAM_STATE_CLOSING);
    xTaskNotifyGive(this->worker_.get_handle());
    return;
  }

  if (!this->current_image_) {
    uvc_host_frame_t *frame;
    if (xQueueReceive(this->frame_queue_, &frame, 0) == pdTRUE) {
      this->reusable_image_->set_frame(frame, this->pending_requesters_);
      this->current_image_ = this->reusable_image_;
      this->pending_requesters_ = 0;
      this->pending_single_requesters_ = 0;
      this->frames_published_++;
      this->bytes_published_ += frame->data_len;
      this->status_clear_warning();
      ESP_LOGV(TAG, "Frame of %zu bytes for requesters 0x%02X", frame->data_len,
               this->current_image_->get_requesters());
      for (uint8_t i = 0; i < this->listener_count_; i++)
        this->listeners_[i]->on_camera_image(this->current_image_);
      return;
    }
  }

  if (!this->has_requested_image_() && this->idle_update_interval_ != 0 &&
      now - this->last_idle_request_ >= this->idle_update_interval_) {
    this->last_idle_request_ = now;
    this->request_image(camera::IDLE);
  }

  if (this->current_image_ || this->frame_wanted_.load() || uxQueueMessagesWaiting(this->frame_queue_) != 0 ||
      !this->has_requested_image_())
    return;
  if (now - this->last_request_ < 1000U / this->framerate_)
    return;
  this->pending_single_requesters_ = this->single_requesters_.exchange(0);
  this->pending_requesters_ = this->pending_single_requesters_ | this->stream_requesters_.load();
  this->last_request_ = now;
  this->frame_wanted_.store(true);
}

void UVCCamera::request_image(camera::CameraRequester requester) {
  this->single_requesters_ |= (1U << requester);
  App.wake_loop_threadsafe();
}

void UVCCamera::start_stream(camera::CameraRequester requester) {
  this->defer([this]() {
    for (uint8_t i = 0; i < this->listener_count_; i++)
      this->listeners_[i]->on_stream_start();
  });
  this->stream_requesters_ |= (1U << requester);
  App.wake_loop_threadsafe();
}

void UVCCamera::stop_stream(camera::CameraRequester requester) {
  this->defer([this]() {
    for (uint8_t i = 0; i < this->listener_count_; i++)
      this->listeners_[i]->on_stream_stop();
  });
  this->stream_requesters_ &= ~(1U << requester);
}

void UVCImageReader::set_image(std::shared_ptr<camera::CameraImage> image) {
  this->image_ = std::move(image);
  this->offset_ = 0;
}

size_t UVCImageReader::available() const {
  if (!this->image_)
    return 0;
  return this->image_->get_data_length() - this->offset_;
}

uint8_t *UVCImageReader::peek_data_buffer() { return this->image_->get_data_buffer() + this->offset_; }

void UVCImageReader::consume_data(size_t consumed) { this->offset_ += consumed; }

void UVCImageReader::return_image() { this->image_.reset(); }

}  // namespace esphome::usb_uvc

#endif
