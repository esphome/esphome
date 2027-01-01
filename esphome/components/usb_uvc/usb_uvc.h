#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_UVC

#include <array>
#include <atomic>
#include <memory>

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

/// An MJPEG frame held from the driver, handed back once every reader has released it, or the JPEG of an encoder.
class UVCImage final : public camera::RequestedImage {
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

  uint8_t *get_data_buffer() override { return this->data_; }
  size_t get_data_length() override { return this->length_; }

 protected:
  uvc_host_frame_t *frame_{nullptr};
  uint8_t *data_{nullptr};
  size_t length_{0};
};

/// What the worker task is doing with the stream. The worker opens a stream from IDLE, moves CLOSING back to IDLE and
/// RESTARTING back to STREAMING; the main loop moves it from STREAMING to CLOSING or RESTARTING.
enum class StreamState : uint8_t {
  STREAM_STATE_IDLE,
  STREAM_STATE_STREAMING,
  STREAM_STATE_CLOSING,
  STREAM_STATE_RESTARTING,
};

/// A USB webcam (UVC) streaming MJPEG, as a camera entity.
class UVCCamera final : public camera::RequestTrackingCamera {
 public:
  UVCCamera(uint16_t vid, uint16_t pid, uint16_t width, uint16_t height, uint8_t framerate, uint8_t frame_buffers,
            uint32_t idle_update_interval)
      : RequestTrackingCamera(idle_update_interval),
        vid_(vid),
        pid_(pid),
        width_(width),
        height_(height),
        framerate_(framerate),
        frame_buffers_(frame_buffers) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  void set_min_frame_interval_ms(uint32_t interval) { this->min_frame_interval_ms_ = interval; }
  // After usb_host has installed the USB Host Library
  float get_setup_priority() const override { return setup_priority::BUS - 1.0f; }

#ifdef USE_USB_UVC_INFRARED
  void set_infrared_camera(camera::Encoder *encoder, uint16_t width, uint16_t height) {
    this->encoder_ = encoder;
    this->infrared_width_ = width;
    this->infrared_height_ = height;
  }
#ifdef USE_SWITCH
  SUB_SWITCH(infrared)
#endif
  /// Show the infrared camera of the webcam instead of the color camera.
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
  SUB_SELECT(power_line_frequency)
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
  bool open_stream_(uint8_t address, uint8_t index);
  void close_stream_();
  void restart_stream_();
#ifdef USE_USB_UVC_INFRARED
  bool is_infrared_open_() const { return this->infrared_open_.load(); }
#else
  static constexpr bool is_infrared_open_() { return false; }
#endif
  /// The format of the color or the infrared camera, whichever is asked for
  uvc_host_stream_format_t wanted_format_() const;
  bool read_formats_(uint8_t address, uint8_t index, size_t &count);
  void take_first_mjpeg_size_(uint8_t address, uint8_t index, uvc_host_stream_format_t &format);
  void log_formats_(uint8_t address, uint8_t index, const uvc_host_stream_format_t &wanted);
#ifdef USE_USB_UVC_INFRARED
  /// Worker task: whether this camera of the device lists the format
  bool has_format_(uint8_t address, uint8_t index, const uvc_host_stream_format_t &wanted);
  /// Driver task: true for a complete frame that is not darker than the one before it
  bool is_lit_frame_(const uvc_host_frame_t *frame);
  /// Encode a grayscale frame into the reusable image and hand the frame back
  bool encode_frame_(uvc_host_frame_t *frame);
  /// Worker task: once no camera is left to try, log what the cameras offer and report the error
  void report_missing_camera_();
  /// Let the worker try all known cameras again
  void retry_cameras_();
#endif
#ifdef USE_USB_UVC_CONTROLS
  void setup_controls_();
  /// Worker task: find the units of the camera, and write the wanted values or read the current ones
  void connect_controls_(uint8_t address, uint8_t index);
  /// Worker task: write the controls that were changed
  void write_controls_();
  /// Worker task: read these controls after writing the wanted value of some of them. One bit per control.
  void transfer_controls_(uint32_t read, uint32_t write);
  void transfer_control_(Control control, bool write);
  void finish_control_(Control control, float value);
  /// One bit per control: has an entity
  uint32_t control_entities_() const;
  void publish_controls_();
  void publish_control_(Control control, float value);
#endif
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  void log_stats_();
  uint32_t stats_frames_{0};
  uint32_t stats_bytes_{0};
  uint32_t bytes_published_{0};
  std::atomic<uint32_t> overflows_{0};
  std::atomic<uint32_t> underflows_{0};
#endif
  /// Never a real frame: the address of the slot itself
  uvc_host_frame_t *closed_marker_() { return reinterpret_cast<uvc_host_frame_t *>(&this->held_frame_); }

  /// Takes the camera with the lowest address and index that was not tried yet; false when there is none
  bool take_connected_camera_(uint8_t &address, uint8_t &index);

  // USB addresses are 1 to 127. A webcam for face recognition is two cameras in one device: color and infrared.
  static constexpr size_t MAX_ADDRESSES = 128;
  static constexpr uint8_t MAX_CAMERAS_PER_DEVICE = 4;
  static constexpr uint8_t ADDRESSES_PER_WORD = 32 / MAX_CAMERAS_PER_DEVICE;
  /// The bit of a camera in the word for its address
  static constexpr uint32_t camera_bit(uint8_t address, uint8_t index) {
    return 1UL << ((address % ADDRESSES_PER_WORD) * MAX_CAMERAS_PER_DEVICE + index);
  }

#ifdef USE_USB_UVC_INFRARED
  static constexpr uint32_t ENCODE_LOG_INTERVAL_MS = 10000;
#endif

  StaticTask worker_;
#ifdef USE_USB_UVC_CONTROLS
#ifdef USE_NUMBER
  number::Number *control_numbers_[CONTROL_FIRST_SWITCH]{};
#endif
#ifdef USE_SWITCH
  switch_::Switch *control_switches_[CONTROL_POWER_LINE_FREQUENCY - CONTROL_FIRST_SWITCH]{};
#endif
  /// Written by the main loop, read by the worker
  std::atomic<float> wanted_values_[CONTROL_COUNT]{};
  /// Written by the worker, read by the main loop
  std::atomic<float> current_values_[CONTROL_COUNT]{};
  /// One bit per control: has a wanted value, still has to be written, has a value to publish
  std::atomic<uint32_t> wanted_{0};
  std::atomic<uint32_t> changed_{0};
  std::atomic<uint32_t> to_publish_{0};
  /// Worker only, one bit per control: automatic modes that are on
  uint32_t automatic_on_{0};
#endif
  std::shared_ptr<UVCImage> reusable_image_;
  std::shared_ptr<UVCImage> current_image_;
  /// The frame the callback kept for the main loop; closed_marker_() while the stream closes, so none is kept then.
  std::atomic<uvc_host_frame_t *> held_frame_{nullptr};
  uvc_host_stream_hdl_t stream_{nullptr};
  uvc_host_frame_info_t *formats_{nullptr};
  uint32_t frames_published_{0};
  /// When the main loop last set frame_wanted_
  uint32_t frame_requested_at_{0};
  /// When the last published frame was due under max_framerate
  uint32_t frame_published_at_{0};
  /// From max_framerate; 0 is no limit
  uint32_t min_frame_interval_ms_{0};
  std::atomic<uint32_t> transfer_errors_{0};
  /// Frames asked for that failed the JPEG check
  std::atomic<uint32_t> rejected_frames_{0};
  /// One bit for each camera (address and index in the device) that arrived and was not tried yet
  std::array<std::atomic<uint32_t>, MAX_ADDRESSES / ADDRESSES_PER_WORD> connected_cameras_{};
#ifdef USE_USB_UVC_INFRARED
  /// The same for each camera that arrived, until it turns out to be gone
  std::array<std::atomic<uint32_t>, MAX_ADDRESSES / ADDRESSES_PER_WORD> known_cameras_{};
  camera::Encoder *encoder_{nullptr};
  /// Driver task only: of the last frame
  uint32_t last_brightness_{0};
  RateLimiter<ENCODE_LOG_INTERVAL_MS> encode_log_;
#endif
  /// Why the last attempt to open the stream failed, for the main loop to log
  std::atomic<esp_err_t> open_error_{ESP_OK};
  uint16_t vid_;
  uint16_t pid_;
  uint16_t width_;
  uint16_t height_;
#ifdef USE_USB_UVC_INFRARED
  uint16_t infrared_width_{0};
  uint16_t infrared_height_{0};
#endif
  uint8_t framerate_;
  uint8_t frame_buffers_;
#ifdef USE_USB_UVC_CONTROLS
  /// The units of the camera that have controls, or 0 for one it does not have
  uint8_t processing_unit_{0};
  uint8_t camera_terminal_{0};
#endif
  std::atomic<StreamState> state_{StreamState::STREAM_STATE_IDLE};
  /// Set by the main loop to ask for one frame, cleared by the frame callback when it keeps one
  std::atomic<uint8_t> frame_wanted_{0};
  std::atomic<uint8_t> disconnected_{0};
#ifdef USE_USB_UVC_INFRARED
  /// What the main loop asked for, and what the worker tried or opened last
  std::atomic<bool> infrared_{false};
  std::atomic<bool> infrared_open_{false};
  /// Worker only: a camera was skipped because it does not have the format
  bool format_missing_{false};
#endif
};

}  // namespace esphome::usb_uvc

#endif
