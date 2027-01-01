#include "usb_uvc.h"

#ifdef USE_USB_UVC

#include <cinttypes>

#include <esp_heap_caps.h>

#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include "jpeg_frame.h"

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
static constexpr size_t MAX_FORMATS = 24;
// Lines logged from a task wait in a small buffer until the main loop prints them; a long list would lose its end
static constexpr uint32_t FORMAT_LOG_INTERVAL_MS = 50;
static constexpr uint32_t STATS_INTERVAL_MS = 10000;
// A stream that delivers no frame asked for in this time is reported. Some cameras need 8 s for the first frame.
static constexpr uint32_t STALL_TIMEOUT_MS = 12000;

// Indexed by uvc_host_stream_format; UVC_VS_FORMAT_DEFAULT and unknown values log as "other"
PROGMEM_STRING_TABLE(FormatStrings, "other", "MJPEG", "YUY2", "H264", "H265", "NV12");
static_assert(UVC_VS_FORMAT_MJPEG == 1 && UVC_VS_FORMAT_NV12 == 5, "FormatStrings must follow uvc_host_stream_format");

void UVCCamera::setup() {
  this->reusable_image_ = std::make_shared<UVCImage>();
  // Used by the worker only; allocated once, so that connects and retries do not use the heap
  this->formats_ =
      RAMAllocator<uvc_host_frame_info_t>(RAMAllocator<uvc_host_frame_info_t>::ALLOC_EXTERNAL).allocate(MAX_FORMATS);
  if (this->formats_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to allocate the format list"));
    return;
  }
  // Opening and closing a stream are control transfers that take up to seconds, so they run off the main loop. The
  // stack is in PSRAM, which the frame buffers need anyway; the task never writes to flash.
  if (!this->worker_.create(&UVCCamera::worker_task, "usb_uvc", WORKER_TASK_STACK_SIZE, this, WORKER_TASK_PRIORITY,
                            true)) {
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
    this->worker_.deallocate();
    return;
  }
  this->setup_idle_requests_();
#ifdef USE_USB_UVC_CONTROLS
  this->setup_controls_();
#endif
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  this->set_interval(STATS_INTERVAL_MS, [this]() { this->log_stats_(); });
#endif
}

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
void UVCCamera::log_stats_() {
  const uint32_t frames = this->frames_published_ - this->stats_frames_;
  ESP_LOGV(TAG,
           "Last %" PRIu32 " s: %" PRIu32 " frames, average %" PRIu32 " bytes; since boot %" PRIu32
           " transfer errors, %" PRIu32 " incomplete JPEG frames, %" PRIu32 " overflows, %" PRIu32 " underflows",
           STATS_INTERVAL_MS / 1000, frames, frames != 0 ? (this->bytes_published_ - this->stats_bytes_) / frames : 0,
           this->transfer_errors_.load(), this->rejected_frames_.load(), this->overflows_.load(),
           this->underflows_.load());
  this->stats_frames_ = this->frames_published_;
  this->stats_bytes_ = this->bytes_published_;
}
#endif

void UVCCamera::dump_config() {
  ESP_LOGCONFIG(TAG,
                "USB camera '%s':\n"
                "  Device: %04X:%04X (0000 is any)\n"
                "  Format: MJPEG %ux%u (0x0 is the first size) at %u fps\n"
                "  Frame buffers: %u",
                LOG_STR_ARG(this->get_log_name()), this->vid_, this->pid_, this->width_, this->height_,
                this->framerate_, this->frame_buffers_);
  if (this->min_frame_interval_ms_ != 0) {
    ESP_LOGCONFIG(TAG, "  Max frame rate: %.1f fps", 1000.0f / static_cast<float>(this->min_frame_interval_ms_));
  }
}

// Driver task: only record the camera; the worker opens the stream
void UVCCamera::driver_event_cb(const uvc_host_driver_event_data_t *event, void *ctx) {
  auto *self = static_cast<UVCCamera *>(ctx);
  // One event for each camera in the device
  if (event->type != UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED ||
      event->device_connected.uvc_stream_index >= MAX_CAMERAS_PER_DEVICE)
    return;
  const uint8_t address = event->device_connected.dev_addr;
  self->connected_cameras_[address / ADDRESSES_PER_WORD].fetch_or(
      1UL << ((address % ADDRESSES_PER_WORD) * MAX_CAMERAS_PER_DEVICE + event->device_connected.uvc_stream_index));
  xTaskNotifyGive(self->worker_.get_handle());
}

void UVCCamera::stream_event_cb(const uvc_host_stream_event_data_t *event, void *ctx) {
  auto *self = static_cast<UVCCamera *>(ctx);
  switch (event->type) {
    case UVC_HOST_TRANSFER_ERROR:
      self->transfer_errors_++;
      break;
    case UVC_HOST_DEVICE_DISCONNECTED:
      self->disconnected_.store(1);
      App.wake_loop_threadsafe();
      break;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    case UVC_HOST_FRAME_BUFFER_OVERFLOW:
      self->overflows_++;
      break;
    case UVC_HOST_FRAME_BUFFER_UNDERFLOW:
      self->underflows_++;
      break;
#endif
    default:
      break;
  }
}

// Driver task: keep a frame only when the main loop asked for one; the others go straight back to the driver
bool UVCCamera::frame_cb(const uvc_host_frame_t *frame, void *ctx) {
  auto *self = static_cast<UVCCamera *>(ctx);
  if (self->frame_wanted_.load() == 0)
    return true;
  if (!is_complete_jpeg(frame->data, frame->data_len)) {
    self->rejected_frames_++;
    return true;
  }
  // Fails while the main loop still has a frame, or once the stream is closing
  uvc_host_frame_t *empty = nullptr;
  if (!self->held_frame_.compare_exchange_strong(empty, const_cast<uvc_host_frame_t *>(frame)))
    return true;
  self->frame_wanted_.store(0);
  App.wake_loop_threadsafe();
  return false;
}

bool UVCCamera::take_connected_camera_(uint8_t &address, uint8_t &index) {
  for (size_t i = 0; i < this->connected_cameras_.size(); i++) {
    const uint32_t bits = this->connected_cameras_[i].load();
    if (bits == 0)
      continue;
    const uint8_t bit = __builtin_ctz(bits);
    this->connected_cameras_[i].fetch_and(~(1UL << bit));
    address = i * ADDRESSES_PER_WORD + bit / MAX_CAMERAS_PER_DEVICE;
    index = bit % MAX_CAMERAS_PER_DEVICE;
    return true;
  }
  return false;
}

void UVCCamera::worker_task(void *param) {
  auto *self = static_cast<UVCCamera *>(param);
  while (true) {
    if (self->state_.load() == StreamState::STREAM_STATE_CLOSING) {
      self->close_stream_();
      self->state_.store(StreamState::STREAM_STATE_IDLE);
    }
    if (self->state_.load() == StreamState::STREAM_STATE_RESTARTING) {
      self->restart_stream_();
      self->state_.store(StreamState::STREAM_STATE_STREAMING);
      self->enable_loop_soon_any_context();
    }
#ifdef USE_USB_UVC_CONTROLS
    if (self->state_.load() == StreamState::STREAM_STATE_STREAMING)
      self->write_controls_();
#endif
    // The other cameras stay marked while one streams, and are tried when it is gone
    uint8_t address;
    uint8_t index;
    if (self->state_.load() == StreamState::STREAM_STATE_IDLE && self->take_connected_camera_(address, index)) {
      for (uint8_t attempt = 1; self->open_stream_(address, index) && attempt < MAX_OPEN_ATTEMPTS; attempt++)
        vTaskDelay(pdMS_TO_TICKS(OPEN_RETRY_MS));
      continue;
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  }
}

// A busy or halted control pipe, a transfer that timed out or failed on the bus, or frame buffers that did not fit
// yet. A missing camera or format (NOT_FOUND), a request the camera stalls (NOT_SUPPORTED) and bad arguments do not
// change on another attempt.
static bool is_transient(esp_err_t err) {
  switch (err) {
    case ESP_FAIL:
    case ESP_ERR_NO_MEM:
    case ESP_ERR_INVALID_STATE:
    case ESP_ERR_INVALID_RESPONSE:
    case ESP_ERR_TIMEOUT:
      return true;
    default:
      return false;
  }
}

// Worker task
static void close_stream(uvc_host_stream_hdl_t stream) {
  const esp_err_t err = uvc_host_stream_close(stream);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Closing the stream failed: %s", esp_err_to_name(err));
  }
}

// Worker task. The driver pauses a bulk stream for good after a transfer error or a stall; stopping it clears the
// halted endpoint, the same way the driver changes the format of a running stream.
void UVCCamera::restart_stream_() {
  esp_err_t err = uvc_host_stream_stop(this->stream_);
  if (err == ESP_OK)
    err = uvc_host_stream_start(this->stream_);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Restarting the stream failed: %s", esp_err_to_name(err));
  }
}

// Worker task. Fills formats_ with the frame sizes the camera lists; false when the list cannot be read.
bool UVCCamera::read_formats_(uint8_t address, uint8_t index, size_t &count) {
  count = MAX_FORMATS;
  return uvc_host_get_frame_list(address, index, reinterpret_cast<uvc_host_frame_info_t(*)[]>(this->formats_),
                                 &count) == ESP_OK;
}

// Worker task. Sets the first MJPEG frame size the camera lists, or leaves 0x0, which fails to open.
void UVCCamera::take_first_mjpeg_size_(uint8_t address, uint8_t index, uvc_host_stream_format_t &format) {
  size_t size;
  if (!this->read_formats_(address, index, size)) {
    ESP_LOGW(TAG, "Reading the frame sizes of camera %u at address %u failed", index, address);
    return;
  }
  for (size_t i = 0; i < size; i++) {
    const auto &f = this->formats_[i];
    if (f.format == UVC_VS_FORMAT_MJPEG) {
      format.h_res = f.h_res;
      format.v_res = f.v_res;
      ESP_LOGD(TAG, "Trying MJPEG %ux%u, the first size of camera %u at address %u", f.h_res, f.v_res, index, address);
      return;
    }
  }
  ESP_LOGW(TAG, "Camera %u at address %u lists no MJPEG size", index, address);
}

void UVCCamera::log_formats_(uint8_t address, uint8_t index) {
  size_t size;
  if (!this->read_formats_(address, index, size))
    return;
  // The driver has just logged its own errors
  vTaskDelay(pdMS_TO_TICKS(FORMAT_LOG_INTERVAL_MS));
  // The driver reports a camera with other IDs the same way as one without the format
  ESP_LOGD(TAG, "Camera %u at address %u is not %04X:%04X (0000 is any) with MJPEG %ux%u at %u fps; it offers:", index,
           address, this->vid_, this->pid_, this->width_, this->height_, this->framerate_);
  if (size == 0) {
    ESP_LOGD(TAG, "  no format that the driver knows");
  }
  for (size_t i = 0; i < size; i++) {
    vTaskDelay(pdMS_TO_TICKS(FORMAT_LOG_INTERVAL_MS));
    const auto &f = this->formats_[i];
    ESP_LOGD(TAG, "  %s %ux%u, default %.1f fps", LOG_STR_ARG(FormatStrings::get_log_str(f.format, 0)), f.h_res,
             f.v_res, f.default_interval != 0 ? 10000000.0f / static_cast<float>(f.default_interval) : 0.0f);
  }
}

// Worker task
bool UVCCamera::open_stream_(uint8_t address, uint8_t index) {
  this->disconnected_.store(0);
  this->held_frame_.store(nullptr);
  uvc_host_stream_config_t config{};
  config.event_cb = &UVCCamera::stream_event_cb;
  config.frame_cb = &UVCCamera::frame_cb;
  config.user_ctx = this;
  config.usb.dev_addr = address;
  config.usb.vid = this->vid_;
  config.usb.pid = this->pid_;
  config.usb.uvc_stream_index = index;
  config.vs_format.h_res = this->width_;
  config.vs_format.v_res = this->height_;
  if (this->width_ == 0)
    this->take_first_mjpeg_size_(address, index, config.vs_format);
  config.vs_format.fps = this->framerate_;
  config.vs_format.format = UVC_VS_FORMAT_MJPEG;
  config.advanced.number_of_frame_buffers = this->frame_buffers_;
  // frame_size 0 takes the frame size the camera reports for the format, urb_size 0 the driver's default
  config.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  config.advanced.number_of_urbs = NUMBER_OF_URBS;

  uvc_host_stream_hdl_t stream = nullptr;
  esp_err_t err = uvc_host_stream_open(&config, STREAM_OPEN_TIMEOUT_MS, &stream);
  if (err == ESP_OK) {
    err = uvc_host_stream_start(stream);
    if (err == ESP_OK) {
      this->stream_ = stream;
      // The other cameras of this device are not tried while it streams; it is unplugged when the stream ends
      this->connected_cameras_[address / ADDRESSES_PER_WORD].fetch_and(
          ~(((1UL << MAX_CAMERAS_PER_DEVICE) - 1) << ((address % ADDRESSES_PER_WORD) * MAX_CAMERAS_PER_DEVICE)));
      // A failure of an earlier attempt that the main loop has not logged yet
      this->open_error_.store(ESP_OK);
#ifdef USE_USB_UVC_CONTROLS
      this->connect_controls_(address, index);
#endif
      this->state_.store(StreamState::STREAM_STATE_STREAMING);
      ESP_LOGI(TAG, "Streaming MJPEG %ux%u at %u fps from camera %u at address %u", config.vs_format.h_res,
               config.vs_format.v_res, this->framerate_, index, address);
      this->enable_loop_soon_any_context();
      return false;
    }
    close_stream(stream);
  } else if (err == ESP_ERR_NOT_FOUND) {
    // The camera is gone, is not the configured one, or does not have the format
    this->log_formats_(address, index);
  }
  this->open_error_.store(err);
  this->enable_loop_soon_any_context();
  return is_transient(err);
}

// Worker task; the main loop holds no frame
void UVCCamera::close_stream_() {
  close_stream(this->stream_);
  this->stream_ = nullptr;
  ESP_LOGI(TAG, "Camera disconnected; %" PRIu32 " frames sent, %" PRIu32 " transfer errors", this->frames_published_,
           this->transfer_errors_.load());
}

void UVCCamera::loop() {
  const StreamState state = this->state_.load();
  if (state != StreamState::STREAM_STATE_STREAMING) {
    // Logged here: the list of formats can fill the buffer for logs of other tasks, and the error would be dropped
    const esp_err_t err = this->open_error_.exchange(ESP_OK);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Opening %04X:%04X MJPEG %ux%u at %u fps failed: %s", this->vid_, this->pid_, this->width_,
               this->height_, this->framerate_, esp_err_to_name(err));
      this->status_set_warning();
    }
    // The worker enables the loop again after opening a stream
    this->disable_loop();
    return;
  }

  // Checked on every pass, so that the warning of a failed open also goes once the stream runs
  const uint32_t now = App.get_loop_component_start_time();
  if (this->frame_wanted_.load() != 0 && now - this->frame_requested_at_ >= STALL_TIMEOUT_MS) {
    if (!this->status_has_warning()) {
      ESP_LOGW(TAG,
               "No frame from the camera for %" PRIu32 " s, restarting the stream; %" PRIu32
               " transfer errors and %" PRIu32 " incomplete JPEG frames since boot",
               STALL_TIMEOUT_MS / 1000, this->transfer_errors_.load(), this->rejected_frames_.load());
      this->status_set_warning();
    }
    // The main loop holds no frame while one is asked for; the warning stays until a frame arrives
    this->frame_requested_at_ = now;
    this->state_.store(StreamState::STREAM_STATE_RESTARTING);
    xTaskNotifyGive(this->worker_.get_handle());
    return;
  }
  if (this->frame_wanted_.load() == 0)
    this->status_clear_warning();

#ifdef USE_USB_UVC_CONTROLS
  this->publish_controls_();
#endif

  // Hand the frame back once every reader has released it
  if (this->current_image_ && this->current_image_.use_count() == 2) {
    uvc_host_frame_return(this->stream_, this->current_image_->get_frame());
    this->current_image_.reset();
  }

  if (this->disconnected_.load()) {
    if (this->current_image_)
      return;
    // The driver does not close a stream that has a frame out. A frame callback that already saw frame_wanted_ can
    // still try to keep a frame after this, so the slot stays closed until the next stream opens.
    this->frame_wanted_.store(0);
    // Asked for but not received: ask again once the camera is back
    this->cancel_request_();
    uvc_host_frame_t *frame = this->held_frame_.exchange(this->closed_marker_());
    if (frame != nullptr)
      uvc_host_frame_return(this->stream_, frame);
    this->state_.store(StreamState::STREAM_STATE_CLOSING);
    xTaskNotifyGive(this->worker_.get_handle());
    return;
  }

  if (!this->current_image_) {
    uvc_host_frame_t *frame = this->held_frame_.exchange(nullptr);
    if (frame != nullptr) {
      const uint8_t requesters = this->complete_request_();
      ESP_LOGVV(TAG, "Frame of %zu bytes for requesters 0x%02X", frame->data_len, requesters);
      this->reusable_image_->set_frame(frame, requesters);
      this->current_image_ = this->reusable_image_;
      this->frames_published_++;
      // Advanced by one interval, not set to now: the gate opens just after a camera frame arrives, and restarting
      // it from each publish would skip a camera frame every time. It never falls more than one interval behind,
      // which absorbs a frame missed to the 16 ms loop but lets at most one early frame out after a pause.
      this->frame_published_at_ += this->min_frame_interval_ms_;
      if (now - this->frame_published_at_ > this->min_frame_interval_ms_)
        this->frame_published_at_ = now - this->min_frame_interval_ms_;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
      this->bytes_published_ += frame->data_len;
#endif
      this->publish_image_(this->current_image_);
      return;
    }
  }

  // Until max_framerate allows the next frame, the frame callback hands every frame back to the driver
  if (this->current_image_ || this->frame_wanted_.load() != 0 || this->held_frame_.load() != nullptr ||
      !this->has_requested_image_() || now - this->frame_published_at_ < this->min_frame_interval_ms_)
    return;
  this->take_requests_();
  this->frame_requested_at_ = now;
  this->frame_wanted_.store(1);
}

}  // namespace esphome::usb_uvc

#endif
