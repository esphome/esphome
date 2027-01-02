#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_VARIANT_ESP32P4

#include <atomic>
#include <memory>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#ifdef USE_MIPI_CSI_ROTATION
#include <driver/ppa.h>
#endif
#include <esp_cam_sensor_types.h>

#include "esphome/components/camera/camera.h"
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/automation.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "jpeg_encoder.h"

namespace esphome::mipi_csi {

/// Payload handed to the `on_image` automation.
struct CameraImageData {
  uint8_t *data;
  size_t length;
};

/// A JPEG frame in the encoder's buffer; the camera reuses it once every shared_ptr is released.
class MipiCsiImage : public camera::RequestedImage {
 public:
  void set_frame(uint8_t *data, size_t length, uint8_t requesters) {
    this->data_ = data;
    this->length_ = length;
    this->requesters_ = requesters;
  }

  uint8_t *get_data_buffer() override { return this->data_; }
  size_t get_data_length() override { return this->length_; }

 protected:
  uint8_t *data_{nullptr};
  size_t length_{0};
};

/// RUNNING to STOPPING and STOPPED to RUNNING are set by the main loop, STOPPING to STOPPED by the capture task.
enum class CaptureState : uint8_t {
  CAPTURE_STATE_STOPPED,
  CAPTURE_STATE_RUNNING,
  CAPTURE_STATE_STOPPING,
};

/// MIPI-CSI camera on the ESP32-P4: V4L2 capture through esp_video, JPEG by the hardware encoder.
class MipiCsiCamera final : public camera::RequestTrackingCamera {
 public:
  /// @param fourcc V4L2 pixel format captured from the video device, which the encoder takes as
  /// @p jpeg_input with @p bytes_per_pixel.
  MipiCsiCamera(const char *sensor_name, i2c::InternalI2CBus *i2c_bus, uint32_t sccb_frequency, uint32_t fourcc,
                uint8_t bytes_per_pixel, jpeg_enc_input_format_t jpeg_input, jpeg_down_sampling_type_t sub_sample,
                uint8_t jpeg_quality, uint8_t frame_buffer_count, uint8_t framerate, uint32_t idle_update_interval,
                esp_cam_sensor_output_format_t sensor_format)
      : RequestTrackingCamera(idle_update_interval),
        sensor_name_(sensor_name),
        i2c_bus_(i2c_bus),
        sccb_frequency_(sccb_frequency),
        fourcc_(fourcc),
        encoder_(jpeg_input, sub_sample, jpeg_quality),
        bytes_per_pixel_(bytes_per_pixel),
        frame_buffer_count_(frame_buffer_count),
        framerate_(framerate),
        sensor_format_(sensor_format) {}

  void set_resolution(uint16_t width, uint16_t height) {
    this->width_ = width;
    this->height_ = height;
    this->resolution_configured_ = true;
  }
  void set_enable_on_boot(bool enable_on_boot) { this->enabled_ = enable_on_boot; }
  /// Bits as in FLIP_*: whether each flip is configured, and its value.
  void set_flip_flags(uint8_t flags) { this->flip_flags_ = flags; }
#ifdef USE_MIPI_CSI_ROTATION
  /// Turn applied to each frame before it is encoded, counter-clockwise as the PPA counts it.
  void set_rotation(ppa_srm_rotation_angle_t angle) { this->rotation_ = angle; }
#endif
  void set_reset_pin(GPIOPin *pin) { this->reset_pin_ = pin; }
  void set_power_pin(GPIOPin *pin) { this->power_pin_ = pin; }
  void set_external_clock(int8_t pin, uint32_t frequency) {
    this->xclk_pin_ = pin;
    this->xclk_frequency_ = frequency;
  }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  /// Starts the camera. If that fails, is_enabled() is false again and enable() can be retried.
  void enable();
  /// Stops the camera and frees its frame buffers. Returns at once; loop() completes it.
  void disable();
  /// What was asked for last. The camera can still be capturing for a moment after disable(), or longer if the sensor
  /// does not answer; status_has_warning() is then set until it stops.
  bool is_enabled() const { return this->enabled_; }

#ifdef USE_MIPI_CSI_IMAGE_CALLBACK
  /// on_image: the frame is valid only during the call
  template<typename F> void add_on_image_callback(F &&callback) {
    this->image_callback_.add(std::forward<F>(callback));
  }
#endif
#ifdef USE_MIPI_CSI_STREAM_CALLBACK
  /// on_stream_start (true) / on_stream_stop (false)
  template<typename F> void add_on_stream_callback(F &&callback) {
    this->stream_callback_.add(std::forward<F>(callback));
  }
#endif
 protected:
  /// One V4L2 capture buffer mapped into our address space.
  struct FrameBuffer {
    uint8_t *data;
    size_t length;
  };

  /// How long to wait before trying again to stop a sensor that did not answer.
  static constexpr uint32_t STOP_RETRY_INTERVAL_MS = 5000;
  /// The most that `frame_buffer_count` allows
  static constexpr size_t MAX_FRAME_BUFFERS = 3;
  static constexpr uint8_t FLIP_HORIZONTAL_SET = 1 << 0;
  static constexpr uint8_t FLIP_HORIZONTAL_ON = 1 << 1;
  static constexpr uint8_t FLIP_VERTICAL_SET = 1 << 2;
  static constexpr uint8_t FLIP_VERTICAL_ON = 1 << 3;

  /// Sets up the sensor on first use and starts capturing. Returns the reason if it fails, else nullptr.
  const LogString *start_();
  /// Lets the capture task take frames. The stream must be on.
  void resume_capture_();
  /// Frees what only setup() creates and marks the component failed.
  void fail_setup_(const LogString *reason);
  /// Starts the camera after setup(), where a failure is only a warning.
  void restart_();
  /// loop() while no frames are captured: completes a stop, then starts again if asked to meanwhile.
  void loop_stopped_();
  /// Returns false if the sensor could not be stopped.
  bool stop_stream_();
  /// Closes the video device and frees the frame buffers. The stream must be off and the capture task paused.
  void release_video_();
  /// Frees the encoder and rotation buffers. No image may be in use.
  void release_encoder_();
  bool start_external_clock_();
  bool init_video_();
  bool select_sensor_format_();
  /// Returns the size of one raw frame, or 0 on failure.
  size_t configure_device_();
  bool start_streaming_(size_t frame_size);
  /// Sets up the encoder, and the rotation in front of it, for frames of the size read back.
  bool init_encoder_(size_t frame_size);
  /// Encodes one captured frame, rotated if configured. Returns the JPEG length, or 0 on failure.
  size_t encode_frame_(const FrameBuffer &frame);
#ifdef USE_MIPI_CSI_ROTATION
  bool is_quarter_turn_() const { return this->rotation_ != PPA_SRM_ROTATION_ANGLE_180; }
  /// The clockwise turn the user configured.
  unsigned rotation_degrees_() const { return (4 - this->rotation_) * 90; }
  bool init_rotation_(size_t frame_size);
  /// Writes a rotated copy of @p frame to rotated_.
  bool rotate_frame_(const uint8_t *frame);
#endif
  /// Calls @p fn with every MIPI-CSI format the sensor offers.
  template<typename F> void for_each_sensor_format_(F &&fn);
  /// Ranks two sensor formats of the same resolution against each other.
  bool is_better_sensor_format_(const esp_cam_sensor_format_t &candidate, const esp_cam_sensor_format_t &current) const;
  /// Reduces the configured frame rate to one the driver can actually produce.
  uint8_t resolve_framerate_(uint8_t sensor_fps) const;
  uint8_t reachable_framerate_(uint8_t sensor_fps) const;
  /// Applies a V4L2 user control, logging a warning if the sensor does not support it.
  void apply_control_(uint32_t id, int32_t value, const LogString *name);
  /// Reads back the format the driver settled on, which the JPEG encoder has to match exactly.
  bool read_back_format_();
#ifdef USE_MIPI_CSI_STREAM_CALLBACK
  void on_stream_change(bool started) override { this->stream_callback_.call(started); }
#endif

  static void capture_task(void *param);

  const char *sensor_name_;
  i2c::InternalI2CBus *i2c_bus_;
  uint32_t sccb_frequency_;
  uint32_t fourcc_;
  uint32_t xclk_frequency_{0};
  GPIOPin *reset_pin_{nullptr};
  GPIOPin *power_pin_{nullptr};
  int fd_{-1};
  StaticVector<FrameBuffer, MAX_FRAME_BUFFERS> buffers_;
  JpegEncoder encoder_;
  QueueHandle_t result_queue_{nullptr};
  TaskHandle_t capture_task_{nullptr};
  std::shared_ptr<MipiCsiImage> reusable_image_;
  std::shared_ptr<MipiCsiImage> current_image_;
  // Compiled only when the automation is configured, so never empty
#ifdef USE_MIPI_CSI_IMAGE_CALLBACK
  CallbackManager<void(CameraImageData)> image_callback_;
#endif
#ifdef USE_MIPI_CSI_STREAM_CALLBACK
  CallbackManager<void(bool)> stream_callback_;
#endif
#ifdef USE_MIPI_CSI_ROTATION
  ppa_client_handle_t ppa_{nullptr};
  uint8_t *rotated_{nullptr};
  size_t rotated_size_{0};
#endif
  uint32_t last_request_{0};
  RateLimiter<STOP_RETRY_INTERVAL_MS> stop_retry_;
  uint16_t width_{0};
  uint16_t height_{0};
#ifdef USE_MIPI_CSI_ROTATION
  uint8_t rotation_{PPA_SRM_ROTATION_ANGLE_0};
#endif
  uint8_t bytes_per_pixel_;
  uint8_t frame_buffer_count_;
  uint8_t framerate_;
  uint8_t flip_flags_{0};
  /// The sensor output that needs no conversion for the configured pixel format
  uint8_t sensor_format_;
  int8_t xclk_pin_{-1};
  bool xclk_running_{false};
  /// The sensor was found and its video device exists; both are kept while the camera is off.
  bool video_ready_{false};
  bool resolution_configured_{false};
  /// What was asked for last; capture_state_ follows it.
  bool enabled_{true};
  std::atomic<CaptureState> capture_state_{CaptureState::CAPTURE_STATE_STOPPED};
  /// Set by the main loop to ask the capture task for one frame, cleared by the task when done.
  std::atomic<bool> frame_wanted_{false};
};

}  // namespace esphome::mipi_csi

#endif
