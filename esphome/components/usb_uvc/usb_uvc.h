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

#include "usb/uvc_host.h"

namespace esphome::usb_uvc {

/// An MJPEG frame held from the driver; the camera hands it back once every reader has released it.
class UVCImage final : public camera::RequestedImage {
 public:
  void set_frame(uvc_host_frame_t *frame, uint8_t requesters) {
    this->frame_ = frame;
    this->requesters_ = requesters;
  }
  uvc_host_frame_t *get_frame() const { return this->frame_; }

  uint8_t *get_data_buffer() override { return this->frame_->data; }
  size_t get_data_length() override { return this->frame_->data_len; }

 protected:
  uvc_host_frame_t *frame_{nullptr};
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

#ifdef USE_USB_UVC_CONTROLS
#ifdef USE_NUMBER
  void set_control_number(Control control, number::Number *entity) {
    this->control_numbers_[control] = entity;
    this->control_entities_ |= 1UL << control;
  }
#endif
#ifdef USE_SWITCH
  void set_control_switch(Control control, switch_::Switch *entity) {
    this->control_switches_[control - CONTROL_FIRST_SWITCH] = entity;
    this->control_entities_ |= 1UL << control;
  }
#endif
#ifdef USE_SELECT
  void set_power_line_frequency_select(select::Select *entity) {
    this->power_line_frequency_select_ = entity;
    this->control_entities_ |= 1UL << CONTROL_POWER_LINE_FREQUENCY;
  }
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
  bool read_formats_(uint8_t address, uint8_t index, size_t &count);
  void take_first_mjpeg_size_(uint8_t address, uint8_t index, uvc_host_stream_format_t &format);
  void log_formats_(uint8_t address, uint8_t index);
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
  /// One bit per control: has an entity
  uint32_t control_entities_{0};
  /// Worker only, one bit per control: automatic modes that are on
  uint32_t automatic_on_{0};
  uint8_t processing_unit_{0};
  uint8_t camera_terminal_{0};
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
  /// Why the last attempt to open the stream failed, for the main loop to log
  std::atomic<esp_err_t> open_error_{ESP_OK};
  uint16_t vid_;
  uint16_t pid_;
  uint16_t width_;
  uint16_t height_;
  uint8_t framerate_;
  uint8_t frame_buffers_;
  std::atomic<StreamState> state_{StreamState::STREAM_STATE_IDLE};
  /// Set by the main loop to ask for one frame, cleared by the frame callback when it keeps one
  std::atomic<uint8_t> frame_wanted_{0};
  std::atomic<uint8_t> disconnected_{0};
};

}  // namespace esphome::usb_uvc

#endif
