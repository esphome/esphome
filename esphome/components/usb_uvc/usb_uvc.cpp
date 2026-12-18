#include "usb_uvc.h"

#if defined(USE_ESP_IDF) && defined(USE_ESP32_VARIANT_ESP32P4)

#include <sdkconfig.h>

#if CONFIG_ESP_VIDEO_ENABLE_USB_UVC_VIDEO_DEVICE

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>

#include <esp_intr_alloc.h>
#include <esp_video_init.h>
#include <esp_video_ioctl.h>
#include <linux/videodev2.h>
#include <usb/usb_host.h>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::usb_uvc {

ESPHOME_LOG_TAG(TAG, "usb_uvc");

static constexpr uint32_t RETRY_MS = 5000;
static constexpr uint32_t IDLE_UPDATE_MS = 10000;
static constexpr uint32_t FRAME_TIMEOUT_MS = 5000;
static constexpr uint32_t ALLOC_RETRY_MS = 1000;
static constexpr uint32_t CONSUMER_POLL_MS = 20;
static constexpr size_t FRAME_ALLOC_GRANULARITY = 4096;

namespace {

// The USB library and all blocking video operations run outside ESPHome's loop.
// Ported from #16944; the USB host component must not own this library as well.
void usb_event_task(void *param) {
  while (true) {
    uint32_t flags = 0;
    if (usb_host_lib_handle_events(portMAX_DELAY, &flags) == ESP_OK) {
      if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS)
        usb_host_device_free_all();
    } else {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
  }
}

class Capture {
 public:
  bool start(uint16_t width, uint16_t height) {
    this->fd_ = open("/dev/video40", O_RDWR);
    if (this->fd_ < 0)
      return false;
    timeval timeout{};
    timeout.tv_usec = 100000;
    if (ioctl(this->fd_, VIDIOC_S_DQBUF_TIMEOUT, &timeout) < 0)
      return false;

    v4l2_format format{};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(this->fd_, VIDIOC_G_FMT, &format) < 0)
      return false;
    // esp_video maps UVC MJPEG to V4L2_PIX_FMT_JPEG.
    format.fmt.pix.pixelformat = V4L2_PIX_FMT_JPEG;
    format.fmt.pix.field = V4L2_FIELD_NONE;
    if (width != 0) {
      format.fmt.pix.width = width;
      format.fmt.pix.height = height;
    } else {
      v4l2_frmsizeenum size{};
      size.pixel_format = V4L2_PIX_FMT_JPEG;
      if (ioctl(this->fd_, VIDIOC_ENUM_FRAMESIZES, &size) < 0 || size.type != V4L2_FRMSIZE_TYPE_DISCRETE)
        return false;
      format.fmt.pix.width = size.discrete.width;
      format.fmt.pix.height = size.discrete.height;
    }
    if (ioctl(this->fd_, VIDIOC_S_FMT, &format) < 0 || ioctl(this->fd_, VIDIOC_G_FMT, &format) < 0)
      return false;
    if (format.fmt.pix.pixelformat != V4L2_PIX_FMT_JPEG && format.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG)
      return false;
    if (width != 0 && (width != format.fmt.pix.width || height != format.fmt.pix.height)) {
      ESP_LOGW(TAG, "Requested %ux%u, negotiated %ux%u", width, height, (unsigned) format.fmt.pix.width,
               (unsigned) format.fmt.pix.height);
    }

    v4l2_requestbuffers request{};
    request.count = MAX_BUFFERS;
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    if (ioctl(this->fd_, VIDIOC_REQBUFS, &request) < 0 || request.count == 0 || request.count > MAX_BUFFERS)
      return false;
    for (unsigned i = 0; i < request.count; i++) {
      v4l2_buffer buffer{};
      buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      buffer.memory = V4L2_MEMORY_MMAP;
      buffer.index = i;
      if (ioctl(this->fd_, VIDIOC_QUERYBUF, &buffer) < 0 || buffer.length == 0)
        return false;
      void *data = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, this->fd_, buffer.m.offset);
      if (data == MAP_FAILED)
        return false;
      this->buffers_[i] = {static_cast<uint8_t *>(data), buffer.length};
      this->count_++;
      if (ioctl(this->fd_, VIDIOC_QBUF, &buffer) < 0)
        return false;
    }
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(this->fd_, VIDIOC_STREAMON, &type) < 0)
      return false;
    this->streaming_ = true;
    ESP_LOGI(TAG, "USB camera streaming %ux%u", (unsigned) format.fmt.pix.width, (unsigned) format.fmt.pix.height);
    return true;
  }

  bool dequeue(v4l2_buffer &buffer) const {
    buffer = {};
    buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffer.memory = V4L2_MEMORY_MMAP;
    return ioctl(this->fd_, VIDIOC_DQBUF, &buffer) == 0;
  }
  bool requeue(v4l2_buffer &buffer) const { return ioctl(this->fd_, VIDIOC_QBUF, &buffer) == 0; }
  const uint8_t *jpeg(const v4l2_buffer &buffer) const {
    if (buffer.index >= this->count_ || (buffer.flags & V4L2_BUF_FLAG_ERROR) != 0)
      return nullptr;
    const auto &mapped = this->buffers_[buffer.index];
    const size_t length = buffer.bytesused;
    if (length < 4 || length > mapped.length)
      return nullptr;
    const auto *data = mapped.data;
    // Reject incomplete or corrupt JPEG payloads before notifying clients.
    return data[0] == 0xFF && data[1] == 0xD8 && data[length - 2] == 0xFF && data[length - 1] == 0xD9 ? data : nullptr;
  }

  // esp_video 2.6.0 retains the started state when STREAMOFF fails after unplug.
  // Keep the original descriptor and retry cleanup instead of opening another reference.
  bool cleanup() {
    if (this->fd_ < 0)
      return true;
    if (this->streaming_) {
      int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      while (ioctl(this->fd_, VIDIOC_STREAMOFF, &type) < 0) {
        ESP_LOGW(TAG, "USB camera STREAMOFF failed (%s); retrying cleanup", strerror(errno));
        vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
      }
      this->streaming_ = false;
    }
    for (unsigned i = 0; i < this->count_; i++)
      munmap(this->buffers_[i].data, this->buffers_[i].length);
    if (close(this->fd_) < 0) {
      // The VFS descriptor may already be released even though esp_video retained its reference.
      // Never reopen an unknown driver state or retry close on a potentially recycled descriptor.
      ESP_LOGE(TAG, "USB camera close failed (%s); reboot required to recover driver", strerror(errno));
      return false;
    }
    this->fd_ = -1;
    return true;
  }

 protected:
  static constexpr unsigned MAX_BUFFERS = 3;
  struct Buffer {
    uint8_t *data;
    size_t length;
  };
  Buffer buffers_[MAX_BUFFERS]{};
  unsigned count_{0};
  int fd_{-1};
  bool streaming_{false};
};

}  // namespace

void UsbUvcCamera::setup() {
  this->reusable_image_ = std::make_shared<UsbUvcImage>();
  this->result_queue_ = xQueueCreate(1, sizeof(size_t));
  if (this->result_queue_ == nullptr) {
    this->mark_failed(LOG_STR("Failed to allocate UVC frame queue"));
    return;
  }
  // ESP32-P4 video initialization runs on core 0, not on the main loop.
  if (xTaskCreatePinnedToCore(capture_task, "usb_uvc", 8192, this, 1, nullptr, 0) != pdPASS) {
    vQueueDelete(this->result_queue_);
    this->result_queue_ = nullptr;
    this->mark_failed(LOG_STR("Failed to create UVC capture task"));
  }
}

void UsbUvcCamera::capture_task(void *param) { static_cast<UsbUvcCamera *>(param)->run_capture_(); }

void UsbUvcCamera::run_capture_() {
  usb_host_config_t host{};
  host.intr_flags = ESP_INTR_FLAG_LEVEL1;
  host.peripheral_map = this->peripheral_map_;
  vTaskDelay(pdMS_TO_TICKS(100));
  while (true) {
    esp_err_t err = usb_host_install(&host);
    if (err == ESP_OK)
      break;
    ESP_LOGW(TAG, "USB host install failed: %s", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
  }
  while (xTaskCreatePinnedToCore(usb_event_task, "uvc_usb_events", 4096, nullptr, 10, nullptr, tskNO_AFFINITY) !=
         pdPASS) {
    ESP_LOGW(TAG, "USB event task allocation failed; retrying");
    vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
  }

  esp_video_init_usb_uvc_config_t uvc{};
  uvc.uvc.uvc_dev_num = 1;
  uvc.uvc.task_stack = 4096;
  uvc.uvc.task_priority = 5;
  uvc.uvc.task_affinity = -1;
  uvc.usb.init_usb_host_lib = false;
  esp_video_init_config_t config{};
  config.usb_uvc = &uvc;
  while (true) {
    esp_err_t err = esp_video_init_with_flags(&config, ESP_VIDEO_INIT_FLAGS_USB_UVC);
    if (err == ESP_OK)
      break;
    ESP_LOGW(TAG, "UVC initialization failed: %s", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
  }

  while (true) {
    {
      Capture capture;
      if (!capture.start(this->width_, this->height_)) {
        ESP_LOGW(TAG, "USB camera not ready (%s); retrying", strerror(errno));
      } else {
        uint32_t last_valid = millis();
        while (true) {
          v4l2_buffer buffer{};
          if (capture.dequeue(buffer)) {
            const uint8_t *data = capture.jpeg(buffer);
            size_t length = 0;
            const bool requested = data != nullptr && this->frame_wanted_.load();
            if (data != nullptr) {
              last_valid = millis();
              if (requested && this->copy_frame_(data, buffer.bytesused))
                length = buffer.bytesused;
            }
            // The mapped driver buffer is returned before an image is published.
            const bool requeued = capture.requeue(buffer);
            if (requested) {
              xQueueSend(this->result_queue_, &length, portMAX_DELAY);
              this->frame_wanted_.store(false);
              App.wake_loop_threadsafe();
            }
            if (!requeued)
              break;
          } else {
            if (errno == ENODEV || errno == ENXIO || errno == EIO)
              break;
            vTaskDelay(pdMS_TO_TICKS(10));
          }
          if (millis() - last_valid >= FRAME_TIMEOUT_MS)
            break;
        }
        ESP_LOGW(TAG, "USB camera stream stalled or disconnected; reopening");
      }
      // Never reopen if the driver's old reference could not be released.
      if (!capture.cleanup()) {
        vTaskDelete(nullptr);
        return;
      }
    }  // All driver buffers are released on this task, never on loop().
    vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
  }
}

bool UsbUvcCamera::copy_frame_(const uint8_t *data, size_t length) {
  // Retain a reusable PSRAM buffer instead of allocating every JPEG.
  if (length > this->frame_capacity_) {
    const size_t capacity = (length + FRAME_ALLOC_GRANULARITY - 1) & ~(FRAME_ALLOC_GRANULARITY - 1);
    // The main loop only requests a frame once all consumers have released it.
    this->frame_.reset();
    this->frame_capacity_ = 0;
    this->frame_ =
        RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).make_unique_array_for_overwrite(capacity);
    if (!this->frame_) {
      ESP_LOGW(TAG, "Failed to allocate %zu bytes for USB camera frame", capacity);
      return false;
    }
    this->frame_capacity_ = capacity;
  }
  memcpy(this->frame_.get(), data, length);
  return true;
}

void UsbUvcCamera::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  if (this->current_image_ && this->current_image_.use_count() == 2)
    this->current_image_.reset();

  size_t length;
  if (!this->current_image_ && xQueueReceive(this->result_queue_, &length, 0) == pdTRUE) {
    this->last_result_ = millis();
    this->retry_delay_ = length == 0 ? ALLOC_RETRY_MS : 0;
    if (length == 0) {
      // Restore only the one-shot requests, including those also requesting a stream.
      this->single_requesters_ |= this->pending_single_requesters_;
    } else {
      this->reusable_image_->set_frame(this->frame_.get(), length, this->pending_requesters_);
      this->current_image_ = this->reusable_image_;
      for (uint16_t i = 0; i < this->listener_count_; i++)
        this->listeners_[i]->on_camera_image(this->current_image_);
    }
    this->pending_requesters_ = 0;
    this->pending_single_requesters_ = 0;
  }

  if (!this->has_requested_image_() && now - this->last_idle_request_ >= IDLE_UPDATE_MS) {
    this->last_idle_request_ = now;
    this->request_image(camera::IDLE);
  }
  if (!this->has_requested_image_())
    return;

  // A scheduler-only wake does not run components with a raised loop_interval.
  // Request a component-phase wake without spinning the main loop.
  if (this->current_image_ || this->frame_wanted_.load() || uxQueueMessagesWaiting(this->result_queue_) != 0) {
    this->set_timeout("capture", CONSUMER_POLL_MS, []() { App.wake_loop_threadsafe(); });
    return;
  }
  const uint32_t elapsed = millis() - this->last_result_;
  const uint32_t delay = std::max(this->interval_ms_, this->retry_delay_);
  if (elapsed < delay) {
    this->set_timeout("capture", delay - elapsed, []() { App.wake_loop_threadsafe(); });
    return;
  }
  this->cancel_timeout("capture");
  this->pending_single_requesters_ = this->single_requesters_.exchange(0);
  this->pending_requesters_ = this->pending_single_requesters_ | this->stream_requesters_.load();
  this->frame_wanted_.store(true);
}

void UsbUvcCamera::dump_config() {
  ESP_LOGCONFIG(TAG, "USB UVC camera '%s':\n  Max frame rate: %.1f fps\n  USB peripheral map: %u",
                LOG_STR_ARG(this->get_log_name()), 1000.0f / this->interval_ms_, this->peripheral_map_);
}

void UsbUvcCamera::add_listener(camera::CameraListener *listener) {
  uint16_t capacity;
  this->listeners_ = static_cast<camera::CameraListener **>(
      callback_manager_grow(this->listeners_, this->listener_count_, capacity, sizeof(camera::CameraListener *)));
  this->listeners_[this->listener_count_++] = listener;
}

camera::CameraImageReader *UsbUvcCamera::create_image_reader() { return new UsbUvcImageReader(); }  // NOLINT

void UsbUvcCamera::request_image(camera::CameraRequester requester) {
  this->single_requesters_ |= (1U << requester);
  App.wake_loop_threadsafe();
}

void UsbUvcCamera::start_stream(camera::CameraRequester requester) {
  this->defer([this]() {
    for (uint16_t i = 0; i < this->listener_count_; i++)
      this->listeners_[i]->on_stream_start();
  });
  this->stream_requesters_ |= (1U << requester);
  App.wake_loop_threadsafe();
}

void UsbUvcCamera::stop_stream(camera::CameraRequester requester) {
  this->defer([this]() {
    for (uint16_t i = 0; i < this->listener_count_; i++)
      this->listeners_[i]->on_stream_stop();
  });
  this->stream_requesters_ &= ~(1U << requester);
}

void UsbUvcImageReader::set_image(std::shared_ptr<camera::CameraImage> image) {
  this->image_ = std::move(image);
  this->offset_ = 0;
}

size_t UsbUvcImageReader::available() const {
  return this->image_ ? this->image_->get_data_length() - this->offset_ : 0;
}

uint8_t *UsbUvcImageReader::peek_data_buffer() { return this->image_->get_data_buffer() + this->offset_; }
void UsbUvcImageReader::consume_data(size_t consumed) { this->offset_ += consumed; }
void UsbUvcImageReader::return_image() { this->image_.reset(); }

}  // namespace esphome::usb_uvc

#endif
#endif
