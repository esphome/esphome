#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include <array>
#include <atomic>
#include <memory>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "esphome/components/camera/camera.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/static_task.h"

#ifdef USE_USB_UVC_CONTROLS
#include "usb_uvc_controls.h"
#endif
#ifdef USE_USB_UVC_INFRARED
#include "esphome/components/camera/encoder.h"
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#endif

#include "usb/uvc_host.h"

namespace esphome::usb_uvc {

/// An MJPEG frame held from the driver, handed back once every reader has released it, or a JPEG of our own encoder.
class UVCImage final : public camera::CameraImage {
 public:
  void set_frame(uvc_host_frame_t *frame, uint8_t requesters) {
    this->frame_ = frame;
    this->data_ = frame->data;
    this->length_ = frame->data_len;
    this->requesters_ = requesters;
  }
#ifdef USE_USB_UVC_INFRARED
  void set_encoded(const camera::EncoderBuffer *jpeg, uint8_t requesters) {
    this->frame_ = nullptr;
    this->data_ = jpeg->get_data();
    this->length_ = jpeg->get_size();
    this->requesters_ = requesters;
  }
#endif
  /// The frame to hand back to the driver, or nullptr
  uvc_host_frame_t *get_frame() const { return this->frame_; }
  uint8_t get_requesters() const { return this->requesters_; }

  uint8_t *get_data_buffer() override { return this->data_; }
  size_t get_data_length() override { return this->length_; }
  bool was_requested_by(camera::CameraRequester requester) const override {
    return (this->requesters_ & (1U << requester)) != 0;
  }

 protected:
  uvc_host_frame_t *frame_{nullptr};
  uint8_t *data_{nullptr};
  size_t length_{0};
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

// USB addresses are 1 to 127
static constexpr size_t MAX_ADDRESSES = 128;

/// What the worker task is doing with the stream. Only the worker moves it away from STREAMING, CLOSING and OPENING;
/// the main loop moves it from STREAMING to CLOSING.
enum class StreamState : uint8_t {
  STREAM_STATE_IDLE,
  STREAM_STATE_OPENING,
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

#ifdef USE_USB_UVC_INFRARED
  void set_infrared_camera(camera::Encoder *encoder, uint16_t width, uint16_t height) {
    this->encoder_ = encoder;
    this->infrared_width_ = width;
    this->infrared_height_ = height;
  }
#ifdef USE_SWITCH
  SUB_SWITCH(infrared)
#endif
  /// Show the infrared camera instead of the color camera.
  void set_infrared(bool infrared);
#endif

#ifdef USE_USB_UVC_CONTROLS
#ifdef USE_NUMBER
  void set_control_number(Control control, number::Number *entity) { this->control_numbers_[control] = entity; }
#endif
#ifdef USE_SWITCH
  void set_control_switch(Control control, switch_::Switch *entity) {
    this->control_switches_[control - CONTROL_FIRST_SWITCH] = entity;
  }
#endif
#ifdef USE_SELECT
  void set_power_line_frequency_select(select::Select *entity) { this->power_line_frequency_select_ = entity; }
#endif
  /// Set a control of the camera, now or as soon as it is connected. The camera gets it again each time it connects.
  void set_control(Control control, float value);
#endif

 protected:
  static void driver_event_cb(const uvc_host_driver_event_data_t *event, void *ctx);
  static void stream_event_cb(const uvc_host_stream_event_data_t *event, void *ctx);
  static bool frame_cb(const uvc_host_frame_t *frame, void *ctx);
  static void worker_task(void *param);

  /// Returns true when opening failed and is worth another attempt.
  bool open_stream_(uint8_t address);
  void close_stream_();
#ifdef USE_USB_UVC_INFRARED
  /// Worker task: ask the camera to light its lamp for every other frame, as Windows Hello does
  void enable_lamp_();
  /// Driver task: true for a complete frame that is not darker than the one before it
  bool is_lit_frame_(const uvc_host_frame_t *frame);
  /// Encode a grayscale frame into the reusable image and hand the frame back
  bool encode_frame_(uvc_host_frame_t *frame);
  camera::Encoder *encoder_{nullptr};
  uint16_t infrared_width_{0};
  uint16_t infrared_height_{0};
  uint32_t last_brightness_{0};
  /// What the main loop asked for, and what the worker has opened
  std::atomic<bool> infrared_{false};
  std::atomic<bool> infrared_open_{false};
  uint8_t open_address_{0};
#endif
  /// Returns false when the device has no camera with this index; found tells whether that one has the format.
  bool log_formats_(uint8_t address, uint8_t index, const uvc_host_stream_format_t &wanted, bool *found);
  void release_image_();
#ifdef USE_USB_UVC_CONTROLS
  /// Worker task: find the units of the camera, and write the wanted values or read the current ones
  void connect_controls_(uint8_t address, uint8_t index);
  /// Worker task: write the controls that were changed
  void write_controls_();
  void transfer_control_(Control control, bool write);
  void publish_controls_();
#endif
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  void log_stats_();
  uint32_t stats_frames_{0};
  uint32_t stats_bytes_{0};
#endif
  bool has_requested_image_() const { return this->single_requesters_ != 0 || this->stream_requesters_ != 0; }

  /// The lowest address of a camera that was not tried yet, 0 when there is none
  uint8_t take_connected_address_();

  StaticTask worker_;
#ifdef USE_USB_UVC_CONTROLS
#ifdef USE_NUMBER
  number::Number *control_numbers_[CONTROL_FIRST_SWITCH]{};
#endif
#ifdef USE_SWITCH
  switch_::Switch *control_switches_[CONTROL_POWER_LINE_FREQUENCY - CONTROL_FIRST_SWITCH]{};
#endif
#ifdef USE_SELECT
  select::Select *power_line_frequency_select_{nullptr};
#endif
  /// Written by the main loop, read by the worker
  std::atomic<float> wanted_values_[CONTROL_COUNT]{};
  /// Written by the worker, read by the main loop
  std::atomic<float> current_values_[CONTROL_COUNT]{};
  /// One bit per control: has a wanted value, still has to be written, has a value to publish
  std::atomic<uint32_t> wanted_{0};
  std::atomic<uint32_t> changed_{0};
  std::atomic<uint32_t> to_publish_{0};
  uint8_t processing_unit_{0};
  uint8_t camera_terminal_{0};
#endif
  std::shared_ptr<UVCImage> reusable_image_;
  std::shared_ptr<UVCImage> current_image_;
  camera::CameraListener **listeners_{nullptr};
  QueueHandle_t frame_queue_{nullptr};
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
  /// One bit for each address of a camera that arrived and was not tried yet
  std::array<std::atomic<uint32_t>, MAX_ADDRESSES / 32> connected_addresses_{};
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
  std::atomic<bool> frame_wanted_{false};
  std::atomic<bool> disconnected_{false};
};

}  // namespace esphome::usb_uvc

#endif
