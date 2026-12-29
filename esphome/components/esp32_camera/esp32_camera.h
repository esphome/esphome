#pragma once

#ifdef USE_ESP32

#include <array>
#include <atomic>
#include <type_traits>
#include <esp_camera.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/components/camera/camera.h"
#include "esphome/core/helpers.h"

#ifdef USE_I2C
#include "esphome/components/i2c/i2c_bus.h"
#endif  // USE_I2C
#ifdef USE_ESP32_CAMERA_RESOLUTION_SELECT
#include "esphome/components/select/select.h"
#endif

namespace esphome::esp32_camera {

class ESP32Camera;

#ifdef USE_ESP32_CAMERA_SENSOR_REGISTERS
/// A masked write to a sensor register, from the sensor_registers list.
struct SensorRegister {
  uint16_t address;
  uint8_t mask;
  uint8_t value;
};
#endif

#ifdef USE_ESP32_CAMERA_INITIAL_STATE
/// Gives the switch, number and select entities their start states; generated from their configuration
void publish_initial_states();

/// Publish the start state of a number or select, unless an earlier on_boot action already set one
template<typename E, typename T> void publish_initial_state(E *entity, T state) {
  if (!entity->has_state())
    entity->publish_state(state);
}

/// Drive a switch to its restored state, or \p state without one, unless an earlier on_boot action already set
/// one. get_initial_state() still opens the saved state then, so a RESTORE_* mode saves later changes.
template<typename S> void restore_initial_state(S *entity, bool state) {
  if (!entity->has_state()) {
    entity->restore(state);
  } else {
    entity->get_initial_state();
  }
}
#endif

// Each value is the driver's framesize_t, so set_frame_size() only casts it.
enum ESP32CameraFrameSize {
  ESP32_CAMERA_SIZE_160X120 = FRAMESIZE_QQVGA,
  ESP32_CAMERA_SIZE_176X144 = FRAMESIZE_QCIF,
  ESP32_CAMERA_SIZE_240X176 = FRAMESIZE_HQVGA,
  ESP32_CAMERA_SIZE_320X240 = FRAMESIZE_QVGA,
  ESP32_CAMERA_SIZE_400X296 = FRAMESIZE_CIF,
  ESP32_CAMERA_SIZE_640X480 = FRAMESIZE_VGA,
  ESP32_CAMERA_SIZE_800X600 = FRAMESIZE_SVGA,
  ESP32_CAMERA_SIZE_1024X768 = FRAMESIZE_XGA,
  ESP32_CAMERA_SIZE_1280X1024 = FRAMESIZE_SXGA,
  ESP32_CAMERA_SIZE_1600X1200 = FRAMESIZE_UXGA,
  ESP32_CAMERA_SIZE_1920X1080 = FRAMESIZE_FHD,
  ESP32_CAMERA_SIZE_720X1280 = FRAMESIZE_P_HD,
  ESP32_CAMERA_SIZE_864X1536 = FRAMESIZE_P_3MP,
  ESP32_CAMERA_SIZE_2048X1536 = FRAMESIZE_QXGA,
  ESP32_CAMERA_SIZE_2560X1440 = FRAMESIZE_QHD,
  ESP32_CAMERA_SIZE_2560X1600 = FRAMESIZE_WQXGA,
  ESP32_CAMERA_SIZE_1080X1920 = FRAMESIZE_P_FHD,
  ESP32_CAMERA_SIZE_2560X1920 = FRAMESIZE_QSXGA,
  ESP32_CAMERA_SIZE_1280X720 = FRAMESIZE_HD,
  ESP32_CAMERA_SIZE_2592X1944 = FRAMESIZE_5MP,
  ESP32_CAMERA_SIZE_96X96 = FRAMESIZE_96X96,
  ESP32_CAMERA_SIZE_128X128 = FRAMESIZE_128X128,
  ESP32_CAMERA_SIZE_240X240 = FRAMESIZE_240X240,
  ESP32_CAMERA_SIZE_320X320 = FRAMESIZE_320X320,
  ESP32_CAMERA_SIZE_480X320 = FRAMESIZE_HVGA,
};

enum ESP32CameraPixelFormat {
  ESP32_PIXEL_FORMAT_RGB565,
  ESP32_PIXEL_FORMAT_YUV422,
  ESP32_PIXEL_FORMAT_YUV420,
  ESP32_PIXEL_FORMAT_GRAYSCALE,
  ESP32_PIXEL_FORMAT_JPEG,
  ESP32_PIXEL_FORMAT_RGB888,
  ESP32_PIXEL_FORMAT_RAW,
  ESP32_PIXEL_FORMAT_RGB444,
  ESP32_PIXEL_FORMAT_RGB555,
};

enum ESP32AgcGainCeiling {
  ESP32_GAINCEILING_2X = GAINCEILING_2X,
  ESP32_GAINCEILING_4X = GAINCEILING_4X,
  ESP32_GAINCEILING_8X = GAINCEILING_8X,
  ESP32_GAINCEILING_16X = GAINCEILING_16X,
  ESP32_GAINCEILING_32X = GAINCEILING_32X,
  ESP32_GAINCEILING_64X = GAINCEILING_64X,
  ESP32_GAINCEILING_128X = GAINCEILING_128X,
};

enum ESP32GainControlMode {
  ESP32_GC_MODE_MANU = false,
  ESP32_GC_MODE_AUTO = true,
};

enum ESP32WhiteBalanceMode {
  ESP32_WB_MODE_AUTO = 0U,
  ESP32_WB_MODE_SUNNY = 1U,
  ESP32_WB_MODE_CLOUDY = 2U,
  ESP32_WB_MODE_OFFICE = 3U,
  ESP32_WB_MODE_HOME = 4U,
};

/// Sensor settings that are left to the sensor default unless configured, in the order of the setter table.
enum ESP32SensorOption : uint8_t {
  ESP32_SENSOR_OPTION_AWB,
  ESP32_SENSOR_OPTION_AWB_GAIN,
  ESP32_SENSOR_OPTION_SHARPNESS,
  ESP32_SENSOR_OPTION_DENOISE,
  ESP32_SENSOR_OPTION_LENC,
  ESP32_SENSOR_OPTION_BPC,
  ESP32_SENSOR_OPTION_WPC,
  ESP32_SENSOR_OPTION_DCW,
  ESP32_SENSOR_OPTION_RAW_GAMMA,
  ESP32_SENSOR_OPTION_COUNT,
};

enum ESP32SpecialEffect {
  ESP32_SPECIAL_EFFECT_NONE = 0U,
  ESP32_SPECIAL_EFFECT_NEGATIVE = 1U,
  ESP32_SPECIAL_EFFECT_GRAYSCALE = 2U,
  ESP32_SPECIAL_EFFECT_RED_TINT = 3U,
  ESP32_SPECIAL_EFFECT_GREEN_TINT = 4U,
  ESP32_SPECIAL_EFFECT_BLUE_TINT = 5U,
  ESP32_SPECIAL_EFFECT_SEPIA = 6U,
};

enum class AutofocusState : uint8_t {
  AUTOFOCUS_STATE_UNSUPPORTED,  // no sensor yet, or one without autofocus
  AUTOFOCUS_STATE_SUPPORTED,    // firmware not loaded since the driver started
  AUTOFOCUS_STATE_LOADED,
};

enum class FramebufferTaskState : uint8_t {
  FRAMEBUFFER_TASK_STATE_STOPPED,   // not running, or about to end
  FRAMEBUFFER_TASK_STATE_RUNNING,   // fetching frames from the driver
  FRAMEBUFFER_TASK_STATE_STOPPING,  // asked to end at its next frame
};

#ifdef USE_ESP32_CAMERA_CAPTURE
enum class CaptureState : uint8_t {
  CAPTURE_STATE_IDLE,       // no single image capture running
  CAPTURE_STATE_WAITING,    // on_capture_start fired, waiting for capture_delay
  CAPTURE_STATE_CAPTURING,  // waiting for the first frame started after the delay
  CAPTURE_STATE_ENDED,      // on_capture_end fired, the next frame is delivered as is
};
#endif  // USE_ESP32_CAMERA_CAPTURE

/* ---------------- CameraImage class ---------------- */
class ESP32CameraImage : public camera::CameraImage {
 public:
  ESP32CameraImage(camera_fb_t *buffer, uint8_t requester);
  camera_fb_t *get_raw_buffer();
  uint8_t *get_data_buffer() override;
  size_t get_data_length() override;
  bool was_requested_by(camera::CameraRequester requester) const override;

 protected:
  camera_fb_t *buffer_;
  uint8_t requesters_;
};

struct CameraImageData {
  uint8_t *data;
  size_t length;
};

/* ---------------- CameraImageReader class ---------------- */
class ESP32CameraImageReader : public camera::CameraImageReader {
 public:
  void set_image(std::shared_ptr<camera::CameraImage> image) override;
  size_t available() const override;
  uint8_t *peek_data_buffer() override;
  void consume_data(size_t consumed) override;
  void return_image() override;

 protected:
  std::shared_ptr<ESP32CameraImage> image_;
  size_t offset_{0};
};

/* ---------------- ESP32Camera class ---------------- */
class ESP32Camera final : public camera::Camera {
 public:
  ESP32Camera();

  /* setters */
  /* -- pin assignment */
  void set_data_pins(std::array<uint8_t, 8> pins);
  void set_vsync_pin(uint8_t pin) { this->config_.pin_vsync = pin; }
  void set_href_pin(uint8_t pin) { this->config_.pin_href = pin; }
  void set_pixel_clock_pin(uint8_t pin) { this->config_.pin_pclk = pin; }
  void set_external_clock(uint8_t pin, uint32_t frequency);
  void set_i2c_pins(uint8_t sda, uint8_t scl);
#ifdef USE_I2C
  void set_i2c_id(i2c::InternalI2CBus *i2c_bus);
#endif  // USE_I2C
  void set_reset_pin(uint8_t pin) { this->config_.pin_reset = pin; }
  void set_power_down_pin(uint8_t pin) { this->config_.pin_pwdn = pin; }
  /* -- image */
  void set_pixel_format(ESP32CameraPixelFormat format);
  /// After setup(), a new size takes effect on update_camera_parameters(), which starts the camera driver again:
  /// the frame buffers are allocated as at boot, a failure is logged and leaves the camera down, and any window is
  /// cleared. The camera comes back with the next update_camera_parameters() that succeeds.
  void set_frame_size(ESP32CameraFrameSize size);
  /// Set the JPEG quality, 6 (best) to 63. Returns false and keeps the current value when it is out of range.
  /// After setup(), JPEG output takes a new value on update_camera_parameters(), and frames converted from
  /// another format use it from the next frame on.
  bool set_jpeg_quality(int quality);
  /// Size of the JPEG frame buffers in bytes, 0 to work it out from the resolution
  void set_jpeg_buffer_size(uint32_t size) { this->jpeg_buffer_size_ = size; }
  void set_vertical_flip(bool vertical_flip) { this->vertical_flip_ = vertical_flip; }
  void set_horizontal_mirror(bool horizontal_mirror) { this->horizontal_mirror_ = horizontal_mirror; }
  void set_contrast(int contrast) { this->contrast_ = contrast; }
  void set_brightness(int brightness) { this->brightness_ = brightness; }
  void set_saturation(int saturation) { this->saturation_ = saturation; }
  void set_special_effect(ESP32SpecialEffect effect) { this->special_effect_ = effect; }
  /* -- exposure */
  void set_aec_mode(ESP32GainControlMode mode) { this->aec_mode_ = mode; }
  void set_aec2(bool aec2) { this->aec2_ = aec2; }
  void set_ae_level(int ae_level) { this->ae_level_ = ae_level; }
  void set_aec_value(uint32_t aec_value) { this->aec_value_ = aec_value; }
  /* -- gains */
  void set_agc_mode(ESP32GainControlMode mode) { this->agc_mode_ = mode; }
  void set_agc_value(uint8_t agc_value) { this->agc_value_ = agc_value; }
  void set_agc_gain_ceiling(ESP32AgcGainCeiling gain_ceiling) { this->agc_gain_ceiling_ = gain_ceiling; }
  /* -- white balance */
  void set_wb_mode(ESP32WhiteBalanceMode mode) { this->wb_mode_ = mode; }
#ifdef USE_ESP32_CAMERA_SENSOR_OPTIONS
  void set_sensor_option(ESP32SensorOption option, int8_t value) { this->sensor_options_[option] = value; }
#endif
  /* -- test */
  void set_test_pattern(bool test_pattern) { this->test_pattern_ = test_pattern; }
  /* -- framerates */
  void set_max_update_interval(uint32_t max_update_interval) { this->max_update_interval_ = max_update_interval; }
  void set_idle_update_interval(uint32_t idle_update_interval) { this->idle_update_interval_ = idle_update_interval; }
  /* -- frame buffer */
  void set_frame_buffer_mode(camera_grab_mode_t mode) { this->config_.grab_mode = mode; }
  void set_frame_buffer_count(uint8_t fb_count);
  void set_frame_buffer_location(camera_fb_location_t fb_location) { this->config_.fb_location = fb_location; }
#ifdef USE_ESP32_CAMERA_CAPTURE
  /* -- single image capture */
  void set_capture_delay(uint16_t capture_delay) { this->capture_delay_ = capture_delay; }
  /// Called with true on capture start and false on capture end
  template<typename F> void add_on_capture_callback(F &&callback) {
    this->capture_callback_.add(std::forward<F>(callback));
  }
#endif  // USE_ESP32_CAMERA_CAPTURE
#ifdef USE_ESP32_CAMERA_SENSOR_REGISTERS
  /// Registers written every time the camera parameters are applied, for options the component does not
  /// model. They are written after the other settings and the window, so they win over them. A window set or
  /// cleared at run time does not write them again; they win again at the next parameter update.
  void set_sensor_registers(const SensorRegister *registers, uint8_t count) {
    this->sensor_registers_ = registers;
    this->sensor_register_count_ = count;
  }
#endif
#ifdef USE_ESP32_CAMERA_SET_SENSOR_REGISTER
  /// Write the bits of value selected by mask to a sensor register now; false when the write fails.
  /// Not kept across a parameter change or a driver restart: put writes that have to persist in the
  /// sensor_registers list.
  bool set_sensor_register(int address, int mask, int value);
#endif
#ifdef USE_ESP32_CAMERA_RESOLUTION_SELECT
  /// Shows the resolution the driver runs at after each start, which can be smaller than the one asked for
  SUB_SELECT(resolution)
#endif
  /// Call a setter, then send the settings to the sensor: what the switch, number and select entities do.
  /// Their ranges and options only hold values the setters accept.
  template<typename R, typename T> void apply_setting(R (ESP32Camera::*setter)(T), std::type_identity_t<T> value) {
    (this->*setter)(value);
    this->update_camera_parameters();
  }
#ifdef USE_ESP32_CAMERA_FORMAT_CONVERSION
  /// Let the ESP32-S3 camera hardware convert the YUV422 the sensor sends
  void set_format_conversion(camera_conv_mode_t conversion) { this->config_.conv_mode = conversion; }
#endif
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
  /// Run one autofocus cycle (OV5640 only). False when the sensor has no autofocus, the camera driver is not
  /// running, the autofocus firmware fails to load, or the focus fails or does not settle in time.
  bool trigger_focus();
  /// True when the sensor has autofocus; meant for lambdas.
  bool supports_autofocus() const { return this->af_state_ != AutofocusState::AUTOFOCUS_STATE_UNSUPPORTED; }
#endif  // USE_ESP32_CAMERA_AUTOFOCUS

  /* public API (derivated) */
  void setup() override;
  void loop() override;
  void dump_config() override;
#ifdef USE_ESP32_CAMERA_CAPTURE
  void on_shutdown() override;
#endif
  /* public API (specific) */
  void start_stream(camera::CameraRequester requester) override;
  void stop_stream(camera::CameraRequester requester) override;
  void request_image(camera::CameraRequester requester) override;
  void update_camera_parameters();

#ifdef USE_ESP32_CAMERA_WINDOW
  /// A rectangle, with (0, 0) at the top left, in the pixels of whatever it is measured against.
  struct Window {
    int offset_x{0};
    int offset_y{0};
    int width{0};
    int height{0};
  };

  /// Read out the given rectangle of the frame, replacing any previous window.
  ///
  /// Only the OV2640, OV3660, OV5640, SC101IOT and SC030IOT take a window. The window is clamped
  /// to the frame. Returns false when the sensor takes no window or rejects the settings.
  bool set_window(int offset_x, int offset_y, int width, int height);

  /// Read out the whole sensor again; changing the frame size does the same.
  bool reset_window();

  /// True when the sensor takes a window in the configured pixel format; meant for lambdas.
  bool supports_window() const;

  /// Window to apply at the end of setup(), in frame pixels.
  void set_initial_window(int offset_x, int offset_y, int width, int height) {
    this->window_ = {offset_x, offset_y, width, height};
  }
#endif  // USE_ESP32_CAMERA_WINDOW

  /// Add a listener to receive camera events
  void add_listener(camera::CameraListener *listener) override { this->listeners_.push_back(listener); }
  camera::CameraImageReader *create_image_reader() override;

 protected:
  /* internal methods */
  bool has_requested_image_() const;
  bool can_return_image_() const;
  bool start_driver_(bool restart);
  bool start_framebuffer_task_();
  void release_current_image_(bool return_frame);
  void restart_driver_step_();
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
  void init_autofocus_();
  /// Upload the autofocus firmware, which blocks for a few seconds; the caller raises the task watchdog.
  bool load_autofocus_();
#endif
#ifdef USE_ESP32_CAMERA_CAPTURE
  void cancel_capture_();
  bool advance_capture_(uint32_t now, uint8_t requesters);
  bool advance_capture_with_frame_(const camera_fb_t *fb);
  void end_capture_();
  void finish_ended_capture_();
#endif  // USE_ESP32_CAMERA_CAPTURE

  static void framebuffer_task(void *pv);

#ifdef USE_ESP32_CAMERA_WINDOW
  void apply_window_();
  void dump_window_config_(sensor_t *sensor);
  sensor_t *window_sensor_() const;

  // The window in effect (before setup() the configured one); a width of 0 means none
  Window window_{};
#endif  // USE_ESP32_CAMERA_WINDOW

  /* attributes */
  /* camera configuration */
  camera_config_t config_{};
  /* -- image */
  bool vertical_flip_{true};
  bool horizontal_mirror_{true};
  int contrast_{0};
  int brightness_{0};
  int saturation_{0};
  ESP32SpecialEffect special_effect_{ESP32_SPECIAL_EFFECT_NONE};
  /* -- exposure */
  ESP32GainControlMode aec_mode_{ESP32_GC_MODE_AUTO};
  bool aec2_{false};
  int ae_level_{0};
  uint32_t aec_value_{300};
  /* -- gains */
  ESP32GainControlMode agc_mode_{ESP32_GC_MODE_AUTO};
  uint8_t agc_value_{0};
  ESP32AgcGainCeiling agc_gain_ceiling_{ESP32_GAINCEILING_2X};
  /* -- white balance */
  ESP32WhiteBalanceMode wb_mode_{ESP32_WB_MODE_AUTO};
#ifdef USE_ESP32_CAMERA_SENSOR_OPTIONS
  /* -- sensor options, SENSOR_OPTION_UNSET when not configured */
  std::array<int8_t, ESP32_SENSOR_OPTION_COUNT> sensor_options_;
#endif
  /* -- Test */
  bool test_pattern_{false};
  /* -- framerates */
  uint32_t max_update_interval_{1000};
  uint32_t idle_update_interval_{15000};
  uint32_t jpeg_buffer_size_{0};  // configured size, 0 when not set

#ifdef USE_ESP32_CAMERA_SENSOR_REGISTERS
  const SensorRegister *sensor_registers_{nullptr};
#endif
  esp_err_t init_error_{ESP_OK};
  bool driver_restart_pending_{false};
#ifdef USE_ESP32_CAMERA_SENSOR_REGISTERS
  uint8_t sensor_register_count_{0};
#endif
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
  AutofocusState af_state_{AutofocusState::AUTOFOCUS_STATE_UNSUPPORTED};
#endif
  std::atomic<FramebufferTaskState> task_state_{FramebufferTaskState::FRAMEBUFFER_TASK_STATE_STOPPED};
  std::shared_ptr<ESP32CameraImage> current_image_;
  std::atomic<uint8_t> single_requesters_{0};
  std::atomic<uint8_t> stream_requesters_{0};
  QueueHandle_t framebuffer_get_queue_;
  QueueHandle_t framebuffer_return_queue_;
  std::vector<camera::CameraListener *> listeners_;

  uint32_t last_idle_request_{0};
  uint32_t last_update_{0};
#if ESPHOME_LOG_LEVEL < ESPHOME_LOG_LEVEL_VERBOSE
  uint32_t last_log_time_{0};
  uint16_t frame_count_{0};
#endif
#ifdef USE_I2C
  i2c::InternalI2CBus *i2c_bus_{nullptr};
#endif  // USE_I2C
#ifdef USE_ESP32_CAMERA_CAPTURE
  LazyCallbackManager<void(bool)> capture_callback_{};
  uint32_t capture_started_{0};   // loop time of on_capture_start
  uint32_t capture_ready_ms_{0};  // esp_timer time in ms when the delay ended, the clock of fb->timestamp
  uint16_t capture_delay_{0};
  CaptureState capture_state_{CaptureState::CAPTURE_STATE_IDLE};
#endif  // USE_ESP32_CAMERA_CAPTURE
  RAMAllocator<camera_fb_t> fb_allocator_{RAMAllocator<camera_fb_t>::ALLOC_INTERNAL};
};

class ESP32CameraImageTrigger final : public Trigger<CameraImageData>, public camera::CameraListener {
 public:
  explicit ESP32CameraImageTrigger(ESP32Camera *parent) { parent->add_listener(this); }
  void on_camera_image(const std::shared_ptr<camera::CameraImage> &image) override {
    CameraImageData camera_image_data{};
    camera_image_data.length = image->get_data_length();
    camera_image_data.data = image->get_data_buffer();
    this->trigger(camera_image_data);
  }
};

class ESP32CameraStreamStartTrigger final : public Trigger<>, public camera::CameraListener {
 public:
  explicit ESP32CameraStreamStartTrigger(ESP32Camera *parent) { parent->add_listener(this); }
  void on_stream_start() override { this->trigger(); }
};

class ESP32CameraStreamStopTrigger final : public Trigger<>, public camera::CameraListener {
 public:
  explicit ESP32CameraStreamStopTrigger(ESP32Camera *parent) { parent->add_listener(this); }
  void on_stream_stop() override { this->trigger(); }
};

}  // namespace esphome::esp32_camera

#endif
