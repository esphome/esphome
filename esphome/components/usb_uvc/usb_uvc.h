#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_ESP32_VARIANT_ESP32P4)

#include <atomic>
#include <memory>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "esphome/components/camera/camera.h"
#include "esphome/core/helpers.h"

namespace esphome::usb_uvc {

/// The capture task cannot overwrite this buffer while a consumer holds an image.
class UsbUvcImage final : public camera::CameraImage {
 public:
  void set_frame(uint8_t *data, size_t length, uint8_t requesters) {
    this->data_ = data;
    this->length_ = length;
    this->requesters_ = requesters;
  }
  uint8_t *get_data_buffer() override { return this->data_; }
  size_t get_data_length() override { return this->length_; }
  bool was_requested_by(camera::CameraRequester requester) const override {
    return (this->requesters_ & (1U << requester)) != 0;
  }

 protected:
  uint8_t *data_{nullptr};
  size_t length_{0};
  uint8_t requesters_{0};
};

class UsbUvcImageReader final : public camera::CameraImageReader {
 public:
  void set_image(std::shared_ptr<camera::CameraImage> image) override;
  size_t available() const override;
  uint8_t *peek_data_buffer() override;
  void consume_data(size_t consumed) override;
  void return_image() override;

 protected:
  std::shared_ptr<camera::CameraImage> image_;
  size_t offset_{0};
};

class UsbUvcCamera final : public camera::Camera {
 public:
  UsbUvcCamera(uint16_t width, uint16_t height, uint32_t interval_ms, unsigned peripheral_map)
      : width_(width), height_(height), interval_ms_(interval_ms), peripheral_map_(peripheral_map) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void add_listener(camera::CameraListener *listener) override;
  camera::CameraImageReader *create_image_reader() override;
  void request_image(camera::CameraRequester requester) override;
  void start_stream(camera::CameraRequester requester) override;
  void stop_stream(camera::CameraRequester requester) override;

 protected:
  static void capture_task(void *param);
  void run_capture_();
  bool copy_frame_(const uint8_t *data, size_t length);
  bool has_requested_image_() const {
    return this->single_requesters_.load() != 0 || this->stream_requesters_.load() != 0;
  }

  const uint16_t width_;
  const uint16_t height_;
  const uint32_t interval_ms_;
  const unsigned peripheral_map_;
  QueueHandle_t result_queue_{nullptr};
  // Written only by the capture task, read by loop after receiving its result.
  RAMUniquePtr<uint8_t[]> frame_;
  size_t frame_capacity_{0};
  std::atomic<bool> frame_wanted_{false};
  std::atomic<uint8_t> single_requesters_{0};
  std::atomic<uint8_t> stream_requesters_{0};
  uint8_t pending_requesters_{0};
  uint8_t pending_single_requesters_{0};
  uint32_t last_result_{0};
  uint32_t retry_delay_{0};
  uint32_t last_idle_request_{0};
  std::shared_ptr<UsbUvcImage> reusable_image_;
  std::shared_ptr<UsbUvcImage> current_image_;
  camera::CameraListener **listeners_{nullptr};
  uint16_t listener_count_{0};
};

}  // namespace esphome::usb_uvc

#endif
