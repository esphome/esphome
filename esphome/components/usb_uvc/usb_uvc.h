#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <array>
#include <atomic>
#include <memory>

#include "esphome/components/camera/camera.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/static_task.h"

#include "usb/uvc_host.h"

namespace esphome::usb_uvc {

/// An MJPEG frame held from the driver; the camera hands it back once every reader has released it.
class UVCImage final : public camera::CameraImage {
 public:
  void set_frame(uvc_host_frame_t *frame, uint8_t requesters) {
    this->frame_ = frame;
    this->requesters_ = requesters;
  }
  uvc_host_frame_t *get_frame() const { return this->frame_; }
  uint8_t get_requesters() const { return this->requesters_; }

  uint8_t *get_data_buffer() override { return this->frame_->data; }
  size_t get_data_length() override { return this->frame_->data_len; }
  bool was_requested_by(camera::CameraRequester requester) const override {
    return (this->requesters_ & (1U << requester)) != 0;
  }

 protected:
  uvc_host_frame_t *frame_{nullptr};
  uint8_t requesters_{0};
};

class UVCImageReader final : public camera::CameraImageReader {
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

/// What the worker task is doing with the stream. The worker opens a stream from IDLE and moves CLOSING back to IDLE;
/// the main loop moves it from STREAMING to CLOSING.
enum class StreamState : uint8_t {
  STREAM_STATE_IDLE,
  STREAM_STATE_STREAMING,
  STREAM_STATE_CLOSING,
};

/// A USB webcam (UVC) streaming MJPEG, as a camera entity.
class UVCCamera final : public camera::Camera {
 public:
  UVCCamera(uint16_t vid, uint16_t pid, uint16_t width, uint16_t height, uint8_t framerate, uint8_t frame_buffers,
            uint32_t idle_update_interval)
      : idle_update_interval_(idle_update_interval),
        vid_(vid),
        pid_(pid),
        width_(width),
        height_(height),
        framerate_(framerate),
        frame_buffers_(frame_buffers) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  // After usb_host has installed the USB Host Library
  float get_setup_priority() const override { return setup_priority::BUS - 1.0f; }

  void add_listener(camera::CameraListener *listener) override {
    uint16_t capacity;
    this->listeners_ = static_cast<camera::CameraListener **>(
        callback_manager_grow(this->listeners_, this->listener_count_, capacity, sizeof(camera::CameraListener *)));
    this->listeners_[this->listener_count_++] = listener;
  }
  camera::CameraImageReader *create_image_reader() override { return new UVCImageReader(); }  // NOLINT
  void request_image(camera::CameraRequester requester) override;
  void start_stream(camera::CameraRequester requester) override;
  void stop_stream(camera::CameraRequester requester) override;

 protected:
  static void driver_event_cb(const uvc_host_driver_event_data_t *event, void *ctx);
  static void stream_event_cb(const uvc_host_stream_event_data_t *event, void *ctx);
  static bool frame_cb(const uvc_host_frame_t *frame, void *ctx);
  static void worker_task(void *param);

  /// Returns true when opening failed and is worth another attempt.
  bool open_stream_(uint8_t address, uint8_t index);
  void close_stream_();
  void log_formats_(uint8_t address, uint8_t index);
  void release_image_();
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  void log_stats_();
  uint32_t stats_frames_{0};
  uint32_t stats_bytes_{0};
#endif
  /// Never a real frame: the address of the slot itself
  uvc_host_frame_t *closed_marker_() { return reinterpret_cast<uvc_host_frame_t *>(&this->held_frame_); }
  bool has_requested_image_() const { return this->single_requesters_ != 0 || this->stream_requesters_ != 0; }

  /// Takes the camera with the lowest address and index that was not tried yet; false when there is none
  bool take_connected_camera_(uint8_t &address, uint8_t &index);

  // USB addresses are 1 to 127. A webcam for face recognition is two cameras in one device: color and infrared.
  static constexpr size_t MAX_ADDRESSES = 128;
  static constexpr uint8_t MAX_CAMERAS_PER_DEVICE = 4;
  static constexpr uint8_t ADDRESSES_PER_WORD = 32 / MAX_CAMERAS_PER_DEVICE;

  StaticTask worker_;
  std::shared_ptr<UVCImage> reusable_image_;
  std::shared_ptr<UVCImage> current_image_;
  camera::CameraListener **listeners_{nullptr};
  /// The frame the callback kept for the main loop. CLOSED while the stream closes, so that no frame is kept then.
  std::atomic<uvc_host_frame_t *> held_frame_{nullptr};
  uvc_host_stream_hdl_t stream_{nullptr};
  uvc_host_frame_info_t *formats_{nullptr};
  uint32_t idle_update_interval_;
  uint32_t last_request_{0};
  uint32_t last_idle_request_{0};
  uint32_t frames_published_{0};
  uint32_t bytes_published_{0};
  std::atomic<uint32_t> transfer_errors_{0};
  std::atomic<uint32_t> overflows_{0};
  std::atomic<uint32_t> underflows_{0};
  /// One bit for each camera (address and index in the device) that arrived and was not tried yet
  std::array<std::atomic<uint32_t>, MAX_ADDRESSES / ADDRESSES_PER_WORD> connected_cameras_{};
  /// Why the last attempt to open the stream failed, for the main loop to log
  std::atomic<esp_err_t> open_error_{ESP_OK};
  uint16_t vid_;
  uint16_t pid_;
  uint16_t width_;
  uint16_t height_;
  uint8_t framerate_;
  uint8_t frame_buffers_;
  uint8_t listener_count_{0};
  /// Who the requested frame is for: streams and single images, and the single images alone
  uint8_t pending_requesters_{0};
  uint8_t pending_single_requesters_{0};
  std::atomic<StreamState> state_{StreamState::STREAM_STATE_IDLE};
  std::atomic<uint8_t> single_requesters_{0};
  std::atomic<uint8_t> stream_requesters_{0};
  /// Set by the main loop to ask for one frame, cleared by the frame callback when it keeps one
  std::atomic<uint8_t> frame_wanted_{0};
  std::atomic<uint8_t> disconnected_{0};
};

}  // namespace esphome::usb_uvc

#endif
