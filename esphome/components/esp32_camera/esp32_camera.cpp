#ifdef USE_ESP32

#include "esp32_camera.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
#include <esp_camera_af.h>
#include "esphome/components/watchdog/watchdog.h"
#endif

#include <freertos/task.h>

namespace esphome::esp32_camera {

ESPHOME_LOG_TAG(TAG, "esp32_camera");

static constexpr size_t MIN_JPEG_BUFFER_SIZE = 8 * 1024;
static constexpr size_t FRAMEBUFFER_TASK_STACK_SIZE = 1792;
#if ESPHOME_LOG_LEVEL < ESPHOME_LOG_LEVEL_VERBOSE
static constexpr uint32_t FRAME_LOG_INTERVAL_MS = 60000;
#endif
static constexpr uint8_t JPEG_QUALITY_MIN = 6;
static constexpr uint8_t JPEG_QUALITY_MAX = 63;
#ifdef USE_ESP32_CAMERA_JPEG_CONVERSION
static constexpr uint8_t MAX_FAILED_CONVERSIONS = 3;
#endif
#ifdef USE_ESP32_CAMERA_CAPTURE
// Below the 5 s snapshot timeout of esp32_camera_web_server, at least 1 s after the longest capture_delay
static constexpr uint32_t CAPTURE_TIMEOUT_MS = 4000;
#endif
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
// Manual unless an autofocus: block says otherwise, so a trigger_focus action alone starts nothing at boot
#ifdef USE_ESP32_CAMERA_AUTOFOCUS_CONTINUOUS
static constexpr bool AF_CONTINUOUS = true;
#else
static constexpr bool AF_CONTINUOUS = false;
#endif
// Bounds the waits for the autofocus firmware and for a focus to finish, the driver fixes the other waits
static constexpr uint32_t AF_TIMEOUT_MS = ESP32_CAMERA_AF_TIMEOUT_MS;
#endif  // USE_ESP32_CAMERA_AUTOFOCUS

// The resolution select's options are the driver's sizes in this order, the option index is the framesize_t
static_assert(FRAMESIZE_INVALID == 25);

#ifdef USE_ESP32_CAMERA_SENSOR_OPTIONS
static constexpr int8_t SENSOR_OPTION_UNSET = INT8_MIN;

struct SensorOptionSetter {
  int (*sensor_t::*setter)(sensor_t *, int);
  const char *name;
};
// Indexed by ESP32SensorOption; a sensor that lacks a feature leaves its function pointer unset
static constexpr SensorOptionSetter SENSOR_OPTION_SETTERS[ESP32_SENSOR_OPTION_COUNT] = {
    {&sensor_t::set_whitebal, "awb"},    {&sensor_t::set_awb_gain, "awb_gain"}, {&sensor_t::set_sharpness, "sharpness"},
    {&sensor_t::set_denoise, "denoise"}, {&sensor_t::set_lenc, "lenc"},         {&sensor_t::set_bpc, "bpc"},
    {&sensor_t::set_wpc, "wpc"},         {&sensor_t::set_dcw, "dcw"},           {&sensor_t::set_raw_gma, "raw_gamma"},
};
#endif

static const char *pixel_format_to_str(pixformat_t format) {
  switch (format) {
    case PIXFORMAT_RGB565:
      return "RGB565";
    case PIXFORMAT_YUV422:
      return "YUV422";
    case PIXFORMAT_YUV420:
      return "YUV420";
    case PIXFORMAT_GRAYSCALE:
      return "GRAYSCALE";
    case PIXFORMAT_JPEG:
      return "JPEG";
    case PIXFORMAT_RGB888:
      return "RGB888";
    case PIXFORMAT_RAW:
      return "RAW";
    case PIXFORMAT_RGB444:
      return "RGB444";
    case PIXFORMAT_RGB555:
      return "RGB555";
    default:
      return "UNKNOWN";
  }
}

/* ---------------- public API (derivated) ---------------- */
void ESP32Camera::setup() {
#ifdef USE_I2C
  if (this->i2c_bus_ != nullptr) {
    this->config_.sccb_i2c_port = this->i2c_bus_->get_port();
  }
#endif

  /* initialize time to now */
  this->last_update_ = millis();

#ifdef USE_ESP32_CAMERA_INITIAL_STATE
  // The entities' start states, restored switch states included, are sent to the sensor below
  publish_initial_states();
#endif

  /* initialize camera */
  if (!this->start_driver_(false)) {
    this->mark_failed();
    return;
  }

  /* initialize camera parameters */
  this->update_camera_parameters();

  /* initialize RTOS */
  this->framebuffer_get_queue_ = xQueueCreate(1, sizeof(camera_fb_t *));
  this->framebuffer_return_queue_ = xQueueCreate(1, sizeof(camera_fb_t *));
  if (!this->start_framebuffer_task_()) {
    this->mark_failed(LOG_STR("Failed to create the framebuffer task"));
    return;
  }
}

void ESP32Camera::dump_config() {
  auto conf = this->config_;
  ESP_LOGCONFIG(TAG,
                "ESP32 Camera:\n"
                "  Name: %s\n"
                "  Internal: %s\n"
                "  Data Pins: D0:%d D1:%d D2:%d D3:%d D4:%d D5:%d D6:%d D7:%d\n"
                "  VSYNC Pin: %d\n"
                "  HREF Pin: %d\n"
                "  Pixel Clock Pin: %d\n"
                "  External Clock: Pin:%d Frequency:%u\n"
                "  I2C Pins: SDA:%d SCL:%d\n"
                "  Reset Pin: %d",
                LOG_STR_ARG(this->get_log_name()), YESNO(this->is_internal()), conf.pin_d0, conf.pin_d1, conf.pin_d2,
                conf.pin_d3, conf.pin_d4, conf.pin_d5, conf.pin_d6, conf.pin_d7, conf.pin_vsync, conf.pin_href,
                conf.pin_pclk, conf.pin_xclk, conf.xclk_freq_hz, conf.pin_sccb_sda, conf.pin_sccb_scl, conf.pin_reset);

  const resolution_info_t &res = resolution[this->config_.frame_size];
  ESP_LOGCONFIG(TAG, "  Resolution: %ux%u", res.width, res.height);
  ESP_LOGCONFIG(TAG, "  Pixel Format: %s", pixel_format_to_str(this->config_.pixel_format));
#ifdef USE_ESP32_CAMERA_FORMAT_CONVERSION
  // The define is only set for the one conversion there is
  ESP_LOGCONFIG(TAG, "  Hardware Conversion: YUV422 to RGB565");
#endif
#ifdef USE_ESP32_CAMERA_CAPTURE
  ESP_LOGCONFIG(TAG, "  Capture Delay: %u ms", this->capture_delay_);
#endif
#ifdef USE_ESP32_CAMERA_JPEG_ENCODER_OPTIONS
  ESP_LOGCONFIG(TAG, "  JPEG Encoder: chroma %s, RGB565 %s endian",
                this->jpeg_chroma_ == CHROMA_444   ? LOG_STR_LITERAL("4:4:4")
                : this->jpeg_chroma_ == CHROMA_422 ? LOG_STR_LITERAL("4:2:2")
                                                   : LOG_STR_LITERAL("4:2:0"),
                this->rgb565_big_endian_ ? LOG_STR_LITERAL("big") : LOG_STR_LITERAL("little"));
#endif

  if (this->init_error_ != ESP_OK) {
    ESP_LOGE(TAG, "  Init Failed: %s", esp_err_to_name(this->init_error_));
    return;
  }

  sensor_t *s = esp_camera_sensor_get();
  if (s == nullptr) {
    ESP_LOGE(TAG, "  Camera sensor not available");
    return;
  }
  auto st = s->status;
  // The sensor's quality is only used for JPEG output; converted frames use the configured one
  const uint8_t quality = conf.pixel_format == PIXFORMAT_JPEG ? st.quality : conf.jpeg_quality;
  ESP_LOGCONFIG(TAG,
                "  JPEG Quality: %u\n"
                "  Framebuffer Count: %u\n"
                "  Framebuffer Location: %s\n"
                "  Contrast: %d\n"
                "  Brightness: %d\n"
                "  Saturation: %d\n"
                "  Vertical Flip: %s\n"
                "  Horizontal Mirror: %s\n"
                "  Special Effect: %u\n"
                "  White Balance Mode: %u",
                quality, conf.fb_count, this->config_.fb_location == CAMERA_FB_IN_PSRAM ? "PSRAM" : "DRAM", st.contrast,
                st.brightness, st.saturation, ONOFF(st.vflip), ONOFF(st.hmirror), st.special_effect, st.wb_mode);
  if (conf.jpeg_buffer_size != 0) {
    ESP_LOGCONFIG(TAG, "  JPEG Buffer Size: %u bytes", (unsigned) conf.jpeg_buffer_size);
  }
  ESP_LOGCONFIG(TAG,
                "  Auto Exposure Control: %u\n"
                "  Auto Exposure Control 2: %u\n"
                "  Auto Exposure Level: %d\n"
                "  Auto Exposure Value: %u\n"
                "  AGC: %u\n"
                "  AGC Gain: %u\n"
                "  Gain Ceiling: %u",
                st.aec, st.aec2, st.ae_level, st.aec_value, st.agc, st.agc_gain, st.gainceiling);
#ifdef USE_ESP32_CAMERA_SENSOR_OPTIONS
  // Only the configured ones: the driver's status does not track settings the sensor runs automatically
  for (uint8_t i = 0; i < ESP32_SENSOR_OPTION_COUNT; i++) {
    if (this->sensor_options_[i] == SENSOR_OPTION_UNSET)
      continue;
    if (s->*SENSOR_OPTION_SETTERS[i].setter == nullptr) {
      ESP_LOGCONFIG(TAG, "  %s: not supported by this sensor", SENSOR_OPTION_SETTERS[i].name);
    } else {
      ESP_LOGCONFIG(TAG, "  %s: %d", SENSOR_OPTION_SETTERS[i].name, this->sensor_options_[i]);
    }
  }
#endif
  ESP_LOGCONFIG(TAG, "  Test Pattern: %s", YESNO(st.colorbar));
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
  // Auto mode loads the firmware at start, so "not loaded" there means the load failed
  ESP_LOGCONFIG(TAG, "  Autofocus: %s (%s)",
                !this->supports_autofocus()                                 ? LOG_STR_LITERAL("not available")
                : this->af_state_ == AutofocusState::AUTOFOCUS_STATE_LOADED ? LOG_STR_LITERAL("loaded")
                                                                            : LOG_STR_LITERAL("not loaded"),
                AF_CONTINUOUS ? LOG_STR_LITERAL("auto") : LOG_STR_LITERAL("manual"));
#endif
#ifdef USE_ESP32_CAMERA_WINDOW
  this->dump_window_config_(s);
#endif
}

void ESP32Camera::loop() {
  if (this->driver_restart_pending_) {
    this->restart_driver_step_();
    return;
  }
  // The driver is down after a failed start, there is nothing to fetch
  if (this->init_error_ != ESP_OK)
    return;

  // Fast path: skip all work when truly idle
  // (no current image, no pending requests, and not time for idle request yet)
  const uint32_t now = App.get_loop_component_start_time();
  if (!this->current_image_ && !this->has_requested_image_()) {
    // Only check idle interval when we're otherwise idle
    if (this->idle_update_interval_ != 0 && now - this->last_idle_request_ > this->idle_update_interval_) {
      this->last_idle_request_ = now;
      this->request_image(camera::IDLE);
    } else {
      return;
    }
  }

  // check if we can return the image
  if (this->can_return_image_())
    this->release_current_image_(true);

  // Check if we should fetch a new image
  if (!this->has_requested_image_())
    return;
  if (this->current_image_.use_count() > 1) {
    // image is still in use
    return;
  }
  if (now - this->last_update_ <= this->max_update_interval_)
    return;
  // Requests that arrive after this wait for the next frame, so none skip a capture or a conversion attempt
  const uint8_t requesters = this->single_requesters_.load();
#ifdef USE_ESP32_CAMERA_CAPTURE
  if (this->advance_capture_(now, requesters))
    return;
#endif

  // request new image
  camera_fb_t *fb;
  if (xQueueReceive(this->framebuffer_get_queue_, &fb, 0L) != pdTRUE) {
    // no frame ready
    ESP_LOGVV(TAG, "No frame ready");
    return;
  }

  if (fb == nullptr) {
    ESP_LOGW(TAG, "Got invalid frame from camera!");
    xQueueSend(this->framebuffer_return_queue_, &fb, portMAX_DELAY);
    return;
  }

#ifdef USE_ESP32_CAMERA_CAPTURE
  if (this->advance_capture_with_frame_(fb)) {
    ESP_LOGV(TAG, "Dropped frame started before the capture delay ended");
    xQueueSend(this->framebuffer_return_queue_, &fb, portMAX_DELAY);
    return;
  }
#endif

#ifdef USE_ESP32_CAMERA_JPEG_CONVERSION
  if (this->config_.pixel_format != PIXFORMAT_JPEG) {
    // for non-JPEG format, we need to convert the frame to JPEG
    uint8_t *jpg_buf;
    size_t jpg_buf_len;
    size_t width = fb->width;
    size_t height = fb->height;
    struct timeval timestamp = fb->timestamp;
#ifdef USE_ESP32_CAMERA_JPEG_ENCODER_OPTIONS
    // The encoder keeps these settings for the whole library, camera_encoder included, so they are only
    // changed around this conversion and put back to the library defaults
    this->set_jpeg_encoder_options_(true);
#endif
    bool ok = frame2jpg(fb, 100 - this->config_.jpeg_quality, &jpg_buf, &jpg_buf_len);
#ifdef USE_ESP32_CAMERA_JPEG_ENCODER_OPTIONS
    this->set_jpeg_encoder_options_(false);
#endif
    // return the original frame buffer to the queue
    xQueueSend(this->framebuffer_return_queue_, &fb, portMAX_DELAY);
    // The encoder stops writing at its 128 KB output buffer but still reports success; a cut-off picture has no
    // end-of-image marker
    if (ok && (jpg_buf_len < 2 || jpg_buf[jpg_buf_len - 2] != 0xFF || jpg_buf[jpg_buf_len - 1] != 0xD9)) {
      ESP_LOGE(TAG, "Converted JPEG is cut off; lower the resolution or raise jpeg_quality");
      free(jpg_buf);  // NOLINT(cppcoreguidelines-no-malloc)
      ok = false;
    }
    // create a new camera_fb_t for the JPEG data
    fb = ok ? this->fb_allocator_.allocate(1) : nullptr;
    if (!ok) {
      ESP_LOGE(TAG, "Failed to convert frame to JPEG!");
    } else if (fb == nullptr) {
      ESP_LOGE(TAG, "Failed to allocate memory for camera frame buffer!");
      free(jpg_buf);  // NOLINT(cppcoreguidelines-no-malloc)
    }
    if (fb == nullptr) {
      this->conversion_failed_(now, requesters);
      return;
    }
    this->failed_conversions_ = 0;
    memset(fb, 0, sizeof(camera_fb_t));
    fb->buf = jpg_buf;
    fb->len = jpg_buf_len;
    fb->width = width;
    fb->height = height;
    fb->format = PIXFORMAT_JPEG;
    fb->timestamp = timestamp;
  }
#endif
  // A request that arrives while this image is handed out is kept for the next frame
  this->single_requesters_.fetch_and(static_cast<uint8_t>(~requesters));
  this->current_image_ = std::make_shared<ESP32CameraImage>(fb, requesters | this->stream_requesters_);

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  ESP_LOGV(TAG, "Got Image: len=%u", fb->len);
#else
  // Initialize log time on first frame to ensure accurate interval measurement
  if (this->frame_count_ == 0) {
    this->last_log_time_ = now;
  }
  this->frame_count_++;
  if (now - this->last_log_time_ >= FRAME_LOG_INTERVAL_MS) {
    ESP_LOGD(TAG, "Received %u images in last %" PRIu32 "s", this->frame_count_, FRAME_LOG_INTERVAL_MS / 1000);
    this->last_log_time_ = now;
    this->frame_count_ = 0;
  }
#endif
#ifdef USE_ESP32_CAMERA_CAPTURE
  this->finish_ended_capture_();
#endif
  for (auto *listener : this->listeners_) {
    listener->on_camera_image(this->current_image_);
  }
  this->last_update_ = now;
}

#ifdef USE_ESP32_CAMERA_JPEG_CONVERSION
// A failed conversion waits like a delivered frame. After a few in a row the pending single requests end without a
// picture, so a scene that never fits does not keep converting; streams keep trying. The count is shared, so a
// single request that comes after failed stream frames may get fewer tries.
void ESP32Camera::conversion_failed_(uint32_t now, uint8_t requesters) {
  this->last_update_ = now;
#ifdef USE_ESP32_CAMERA_CAPTURE
  this->finish_ended_capture_();
#endif
  if (++this->failed_conversions_ < MAX_FAILED_CONVERSIONS)
    return;
  this->failed_conversions_ = 0;
  if ((this->single_requesters_.fetch_and(static_cast<uint8_t>(~requesters)) & requesters) != 0) {
    ESP_LOGW(TAG, "Giving up on the single image after %u failed conversions", MAX_FAILED_CONVERSIONS);
  }
}
#endif

/* ---------------- constructors ---------------- */
ESP32Camera::ESP32Camera() {
#ifdef USE_ESP32_CAMERA_SENSOR_OPTIONS
  this->sensor_options_.fill(SENSOR_OPTION_UNSET);
#endif
  this->config_.pin_pwdn = -1;
  this->config_.pin_reset = -1;
  this->config_.pin_xclk = -1;
  this->config_.ledc_timer = LEDC_TIMER_0;
  this->config_.ledc_channel = LEDC_CHANNEL_0;
  this->config_.pixel_format = PIXFORMAT_JPEG;
  this->config_.frame_size = FRAMESIZE_VGA;  // 640x480
  this->config_.jpeg_quality = 10;
  this->config_.fb_count = 1;
  this->config_.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  this->config_.fb_location = CAMERA_FB_IN_PSRAM;
}

/* ---------------- setters ---------------- */
/* set pin assignment */
void ESP32Camera::set_data_pins(std::array<uint8_t, 8> pins) {
  this->config_.pin_d0 = pins[0];
  this->config_.pin_d1 = pins[1];
  this->config_.pin_d2 = pins[2];
  this->config_.pin_d3 = pins[3];
  this->config_.pin_d4 = pins[4];
  this->config_.pin_d5 = pins[5];
  this->config_.pin_d6 = pins[6];
  this->config_.pin_d7 = pins[7];
}
void ESP32Camera::set_external_clock(uint8_t pin, uint32_t frequency) {
  this->config_.pin_xclk = pin;
  this->config_.xclk_freq_hz = frequency;
}
void ESP32Camera::set_i2c_pins(uint8_t sda, uint8_t scl) {
  this->config_.pin_sccb_sda = sda;
  this->config_.pin_sccb_scl = scl;
}
#ifdef USE_I2C
void ESP32Camera::set_i2c_id(i2c::InternalI2CBus *i2c_bus) {
  this->i2c_bus_ = i2c_bus;
  this->config_.pin_sccb_sda = -1;
  this->config_.pin_sccb_scl = -1;
}
#endif  // USE_I2C

/* set image parameters */
void ESP32Camera::set_frame_size(ESP32CameraFrameSize size) {
  this->config_.frame_size = static_cast<framesize_t>(size);
}
bool ESP32Camera::set_jpeg_quality(int quality) {
  // 0 is only the configuration value for "no conversion", it is no quality to apply
#ifdef USE_ESP32_CAMERA_JPEG_CONVERSION
  const bool in_use = true;
#else
  const bool in_use = this->config_.pixel_format == PIXFORMAT_JPEG;
#endif
  if (quality == 0 ? in_use : (quality < JPEG_QUALITY_MIN || quality > JPEG_QUALITY_MAX)) {
    ESP_LOGE(TAG, "JPEG quality %d is not valid, use %u to %u", quality, JPEG_QUALITY_MIN, JPEG_QUALITY_MAX);
    return false;
  }
  this->config_.jpeg_quality = quality;
  return true;
}
void ESP32Camera::set_pixel_format(ESP32CameraPixelFormat format) {
  switch (format) {
    case ESP32_PIXEL_FORMAT_RGB565:
      this->config_.pixel_format = PIXFORMAT_RGB565;
      break;
    case ESP32_PIXEL_FORMAT_YUV422:
      this->config_.pixel_format = PIXFORMAT_YUV422;
      break;
    case ESP32_PIXEL_FORMAT_YUV420:
      this->config_.pixel_format = PIXFORMAT_YUV420;
      break;
    case ESP32_PIXEL_FORMAT_GRAYSCALE:
      this->config_.pixel_format = PIXFORMAT_GRAYSCALE;
      break;
    case ESP32_PIXEL_FORMAT_JPEG:
      this->config_.pixel_format = PIXFORMAT_JPEG;
      break;
    case ESP32_PIXEL_FORMAT_RGB888:
      this->config_.pixel_format = PIXFORMAT_RGB888;
      break;
    case ESP32_PIXEL_FORMAT_RAW:
      this->config_.pixel_format = PIXFORMAT_RAW;
      break;
    case ESP32_PIXEL_FORMAT_RGB444:
      this->config_.pixel_format = PIXFORMAT_RGB444;
      break;
    case ESP32_PIXEL_FORMAT_RGB555:
      this->config_.pixel_format = PIXFORMAT_RGB555;
      break;
  }
}
/* set exposure parameters */
/* set gains parameters */
/* set white balance */
/* set test mode */
/* set fps */
/* set frame buffer parameters */
void ESP32Camera::set_frame_buffer_count(uint8_t fb_count) {
  this->config_.fb_count = fb_count;
  this->set_frame_buffer_mode(fb_count > 1 ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY);
}

/* ---------------- public API (specific) ---------------- */
void ESP32Camera::start_stream(camera::CameraRequester requester) {
  for (auto *listener : this->listeners_) {
    listener->on_stream_start();
  }
  this->stream_requesters_ |= (1U << requester);
}
void ESP32Camera::stop_stream(camera::CameraRequester requester) {
  for (auto *listener : this->listeners_) {
    listener->on_stream_stop();
  }
  this->stream_requesters_ &= ~(1U << requester);
}
void ESP32Camera::request_image(camera::CameraRequester requester) { this->single_requesters_ |= (1U << requester); }
camera::CameraImageReader *ESP32Camera::create_image_reader() { return new ESP32CameraImageReader; }
void ESP32Camera::update_camera_parameters() {
  // A failed setup() is final, a restart is already on its way and ends by applying everything
  if (this->is_failed() || this->driver_restart_pending_)
    return;
  sensor_t *s = esp_camera_sensor_get();
  // Another frame size, or a driver that is down after a failed start, needs the driver started again.
  // Before setup() there is neither a sensor nor an error, and set_frame_size() only has to store the size.
  if (this->init_error_ != ESP_OK || (s != nullptr && s->status.framesize != this->config_.frame_size)) {
    this->driver_restart_pending_ = true;
    return;
  }
  if (s == nullptr) {
    return;
  }
  /* update image */
  s->set_vflip(s, this->vertical_flip_);
  s->set_hmirror(s, this->horizontal_mirror_);
  s->set_contrast(s, this->contrast_);
  s->set_brightness(s, this->brightness_);
  s->set_saturation(s, this->saturation_);
  s->set_special_effect(s, (int) this->special_effect_);  // 0 to 6
  // Other formats are converted in loop(), which reads the quality for every frame
  if (this->config_.pixel_format == PIXFORMAT_JPEG)
    s->set_quality(s, this->config_.jpeg_quality);
  /* update exposure */
  s->set_exposure_ctrl(s, (bool) this->aec_mode_);
  s->set_aec2(s, this->aec2_);            // 0 = disable , 1 = enable
  s->set_ae_level(s, this->ae_level_);    // -2 to 2
  s->set_aec_value(s, this->aec_value_);  // 0 to 1200
  /* update gains */
  s->set_gain_ctrl(s, (bool) this->agc_mode_);
  s->set_agc_gain(s, (int) this->agc_value_);  // 0 to 30
  s->set_gainceiling(s, (gainceiling_t) this->agc_gain_ceiling_);
  /* update white balance mode */
  s->set_wb_mode(s, (int) this->wb_mode_);  // 0 to 4
#ifdef USE_ESP32_CAMERA_SENSOR_OPTIONS
  /* update the configured sensor options */
  for (uint8_t i = 0; i < ESP32_SENSOR_OPTION_COUNT; i++) {
    const int8_t value = this->sensor_options_[i];
    if (value == SENSOR_OPTION_UNSET)
      continue;
    const auto setter = s->*SENSOR_OPTION_SETTERS[i].setter;
    if (setter == nullptr) {
      ESP_LOGW(TAG, "The sensor has no '%s' setting", SENSOR_OPTION_SETTERS[i].name);
    } else if (const int ret = setter(s, value);
               // The OV7725 returns its new AWB state, so only a negative AWB result is a failure
               i == ESP32_SENSOR_OPTION_AWB ? ret < 0 : ret != 0) {
      ESP_LOGW(TAG, "The sensor rejected '%s'", SENSOR_OPTION_SETTERS[i].name);
    }
  }
  // The OV5640 'awb_gain' setter resets the mode to auto. Only a preset is set again: the GC0308's auto mode
  // turns AWB back on.
  if (this->wb_mode_ != ESP32_WB_MODE_AUTO)
    s->set_wb_mode(s, (int) this->wb_mode_);
#endif
  /* update test pattern */
  s->set_colorbar(s, this->test_pattern_);
#ifdef USE_ESP32_CAMERA_WINDOW
  // The window's readout address depends on mirror and flip
  this->apply_window_();
#endif
}

/* ---------------- Internal methods ---------------- */
bool ESP32Camera::has_requested_image_() const { return this->single_requesters_ || this->stream_requesters_; }
bool ESP32Camera::can_return_image_() const { return this->current_image_.use_count() == 1; }
// Starts the driver with config_, or stops and starts it again when restart is set. The driver lowers a frame size
// the sensor does not take, config_ follows it.
bool ESP32Camera::start_driver_(bool restart) {
  if (this->config_.pixel_format == PIXFORMAT_JPEG) {
    // A configured size is used as given, and so is a custom size set in the driver's sdkconfig. Otherwise the
    // driver sizes the JPEG buffer as width * height / 5, which cuts off frames at the smallest sizes. Worked out
    // at every start, as the resolution can change at run time.
    uint32_t size = this->jpeg_buffer_size_;
#ifdef CONFIG_CAMERA_JPEG_MODE_FRAME_SIZE_AUTO
    const resolution_info_t &res = resolution[this->config_.frame_size];
    if (size == 0 && res.width * res.height / 5 < MIN_JPEG_BUFFER_SIZE)
      size = MIN_JPEG_BUFFER_SIZE;
#endif
    this->config_.jpeg_buffer_size = size;
  }
  const esp_err_t err = restart ? esp_camera_reconfigure(&this->config_) : esp_camera_init(&this->config_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_camera_init failed: %s", esp_err_to_name(err));
    this->init_error_ = err;
    return false;
  }
  this->init_error_ = ESP_OK;
  sensor_t *s = esp_camera_sensor_get();
  if (s != nullptr)
    this->config_.frame_size = s->status.framesize;
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
  this->init_autofocus_();
#endif
#ifdef USE_ESP32_CAMERA_RESOLUTION_SELECT
  // Last, so an on_value automation already sees the new autofocus state and window
  if (s != nullptr && s->status.framesize < FRAMESIZE_INVALID)
    this->resolution_select_->publish_state(s->status.framesize);
#endif
  return true;
}
#ifdef USE_ESP32_CAMERA_JPEG_ENCODER_OPTIONS
// The esp32-camera encoder defaults, restored after the camera's own conversion so that
// camera_encoder is not affected. Check them again when the library version is bumped.
static constexpr chroma_t LIBRARY_DEFAULT_CHROMA = CHROMA_420;
static constexpr bool LIBRARY_DEFAULT_RGB565_BIG_ENDIAN = true;

void ESP32Camera::set_jpeg_encoder_options_(bool configured) {
  jpgSetChroma(configured ? this->jpeg_chroma_ : LIBRARY_DEFAULT_CHROMA);
  jpgSetRgb565BE(configured ? this->rgb565_big_endian_ : LIBRARY_DEFAULT_RGB565_BIG_ENDIAN);
}
#endif
#ifdef USE_ESP32_CAMERA_AUTOFOCUS
void ESP32Camera::init_autofocus_() {
  // The sensor lost the firmware with the driver restart
  if (!esp_camera_af_is_supported(esp_camera_sensor_get())) {
    this->af_state_ = AutofocusState::AUTOFOCUS_STATE_UNSUPPORTED;
    ESP_LOGW(TAG, "Sensor has no autofocus");
    return;
  }
  this->af_state_ = AutofocusState::AUTOFOCUS_STATE_SUPPORTED;
  // Loading blocks for seconds, so manual mode leaves it to the first trigger_focus()
  if (AF_CONTINUOUS) {
    // The upload outlasts the default task watchdog
    watchdog::WatchdogManager wdm(ESP32_CAMERA_AF_WATCHDOG_MS);
    this->load_autofocus_();
  }
}
bool ESP32Camera::load_autofocus_() {
  sensor_t *s = esp_camera_sensor_get();
  // Loading the firmware and starting the continuous focus both block, so they are separate steps with
  // the watchdog fed in between
  App.feed_wdt();
  esp_camera_af_config_t af_config{};
  af_config.mode = ESP_CAMERA_AF_MODE_MANUAL;
  af_config.timeout_ms = AF_TIMEOUT_MS;
  esp_err_t err = esp_camera_af_init(s, &af_config);
  App.feed_wdt();
  if (AF_CONTINUOUS && err == ESP_OK) {
    err = esp_camera_af_set_mode(s, ESP_CAMERA_AF_MODE_AUTO);
    App.feed_wdt();
  }
  if (err != ESP_OK) {
    // The state stays supported, so the next trigger_focus() tries again
    ESP_LOGW(TAG, "Autofocus init failed: %s", esp_err_to_name(err));
    return false;
  }
  this->af_state_ = AutofocusState::AUTOFOCUS_STATE_LOADED;
  return true;
}
bool ESP32Camera::trigger_focus() {
  // After a failed restart the driver is down and the state below is stale
  if (!this->supports_autofocus() || this->driver_restart_pending_ || this->init_error_ != ESP_OK)
    return false;
  // One scope covers the firmware upload and the trigger
  watchdog::WatchdogManager wdm(ESP32_CAMERA_AF_WATCHDOG_MS);
  if (this->af_state_ != AutofocusState::AUTOFOCUS_STATE_LOADED && !this->load_autofocus_())
    return false;
  // The driver waits up to 2 s twice for the sensor to acknowledge, then the lens is still moving
  sensor_t *s = esp_camera_sensor_get();
  App.feed_wdt();
  esp_err_t err = esp_camera_af_trigger(s);
  App.feed_wdt();
  if (err == ESP_OK) {
    esp_camera_af_status_t status{};
    err = esp_camera_af_wait(s, AF_TIMEOUT_MS, &status);
    App.feed_wdt();
    if (err == ESP_OK && !status.focused)
      err = ESP_FAIL;
  }
  // The OV5640 firmware takes a single focus command in place of the continuous one, so an auto mode that
  // was configured has to be started again
  if (AF_CONTINUOUS) {
    const esp_err_t resume = esp_camera_af_set_mode(s, ESP_CAMERA_AF_MODE_AUTO);
    App.feed_wdt();
    if (resume != ESP_OK) {
      ESP_LOGW(TAG, "Continuous autofocus could not be resumed: %s", esp_err_to_name(resume));
    }
  }
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Autofocus trigger failed: %s", esp_err_to_name(err));
  } else {
    ESP_LOGD(TAG, "Autofocus done");
  }
  return err == ESP_OK;
}
#endif  // USE_ESP32_CAMERA_AUTOFOCUS

bool ESP32Camera::start_framebuffer_task_() {
  this->task_state_.store(FramebufferTaskState::FRAMEBUFFER_TASK_STATE_RUNNING);
  if (xTaskCreatePinnedToCore(&ESP32Camera::framebuffer_task,
                              "framebuffer_task",           // name
                              FRAMEBUFFER_TASK_STACK_SIZE,  // stack size
                              this,                         // task pv params
                              1,                            // priority
                              nullptr,                      // handle
                              1                             // core
                              ) != pdPASS) {
    this->task_state_.store(FramebufferTaskState::FRAMEBUFFER_TASK_STATE_STOPPED);
    this->init_error_ = ESP_ERR_NO_MEM;
    return false;
  }
  return true;
}
// Frees what the current image holds. The camera frame goes back to the driver only when return_frame is set.
void ESP32Camera::release_current_image_(bool return_frame) {
#ifdef USE_ESP32_CAMERA_JPEG_CONVERSION
  // Must match the check that made the image; jpeg_quality can change in between, the format cannot
  if (this->config_.pixel_format != PIXFORMAT_JPEG) {
    // for non-JPEG format, we need to free the data and raw buffer
    auto *jpg_buf = this->current_image_->get_data_buffer();
    free(jpg_buf);  // NOLINT(cppcoreguidelines-no-malloc)
    auto *fb = this->current_image_->get_raw_buffer();
    this->fb_allocator_.deallocate(fb, 1);
  } else
#endif
  {
    if (return_frame) {
      auto *fb = this->current_image_->get_raw_buffer();
      xQueueSend(this->framebuffer_return_queue_, &fb, portMAX_DELAY);
    }
  }
  this->current_image_.reset();
}
// One loop pass of a driver restart: wait for the readers of the last image, end the framebuffer task, then start
// the driver again with the new frame size. A failed start is logged and leaves the camera down.
void ESP32Camera::restart_driver_step_() {
  // The driver frees all frame buffers, so nothing may keep reading one
  if (this->current_image_) {
    if (!this->can_return_image_())
      return;
    this->release_current_image_(false);
  }
#ifdef USE_ESP32_CAMERA_CAPTURE
  this->cancel_capture_();
  this->finish_ended_capture_();
#endif

  // Only this thread moves RUNNING to STOPPING, and the task only ends once it sees STOPPING
  if (this->task_state_.load() == FramebufferTaskState::FRAMEBUFFER_TASK_STATE_RUNNING)
    this->task_state_.store(FramebufferTaskState::FRAMEBUFFER_TASK_STATE_STOPPING);
  if (this->task_state_.load() != FramebufferTaskState::FRAMEBUFFER_TASK_STATE_STOPPED) {
    // The task ends once it gets a frame back: drop the one it hands over and send an empty one
    camera_fb_t *fb = nullptr;
    while (xQueueReceive(this->framebuffer_get_queue_, &fb, 0) == pdTRUE) {
      // dropped
    }
    fb = nullptr;
    xQueueSend(this->framebuffer_return_queue_, &fb, 0);
    return;
  }

  // The task is gone, the queues only hold frames of the old buffers
  xQueueReset(this->framebuffer_get_queue_);
  xQueueReset(this->framebuffer_return_queue_);
  this->driver_restart_pending_ = false;
#ifdef USE_ESP32_CAMERA_WINDOW
  // The window is in pixels of the old frame size
  this->window_ = {};
#endif
  if (!this->start_driver_(true)) {
    this->status_set_error();
    return;
  }
  this->update_camera_parameters();
  // A failed task start counts as a failed restart: the next update_camera_parameters() tries again
  if (!this->start_framebuffer_task_()) {
    this->status_set_error(LOG_STR("Failed to create the framebuffer task"));
    return;
  }
  this->status_clear_error();
}
#ifdef USE_ESP32_CAMERA_CAPTURE
void ESP32Camera::cancel_capture_() {
  if (this->capture_state_ == CaptureState::CAPTURE_STATE_WAITING ||
      this->capture_state_ == CaptureState::CAPTURE_STATE_CAPTURING)
    this->end_capture_();
}
// Advances the capture before a frame is fetched. Returns true while the delay runs and frames stay queued.
bool ESP32Camera::advance_capture_(uint32_t now, uint8_t requesters) {
  // A running stream is served as is, the delay never applies per frame
  if (this->stream_requesters_ != 0) {
    this->cancel_capture_();
    return false;
  }
  switch (this->capture_state_) {
    case CaptureState::CAPTURE_STATE_IDLE:
      // Idle requests never use the delay
      if ((requesters & ~(1U << camera::IDLE)) == 0)
        return false;
      this->capture_state_ = CaptureState::CAPTURE_STATE_WAITING;
      this->capture_started_ = now;
      ESP_LOGV(TAG, "Capture start, waiting %u ms", this->capture_delay_);
      this->capture_callback_.call(true);
      [[fallthrough]];
    case CaptureState::CAPTURE_STATE_WAITING:
      if (now - this->capture_started_ < this->capture_delay_)
        return true;
      this->capture_ready_ms_ = static_cast<uint32_t>(millis_64());
      this->capture_state_ = CaptureState::CAPTURE_STATE_CAPTURING;
      break;
    case CaptureState::CAPTURE_STATE_CAPTURING:
      if (now - this->capture_started_ > CAPTURE_TIMEOUT_MS) {
        ESP_LOGW(TAG, "No frame after capture delay, delivering next frame");
        this->end_capture_();
      }
      break;
    case CaptureState::CAPTURE_STATE_ENDED:
      break;
  }
  return false;
}
// Advances the capture with a fetched frame. Returns true for a frame that started before the delay ended,
// the first frame started after that ends the capture.
bool ESP32Camera::advance_capture_with_frame_(const camera_fb_t *fb) {
  if (this->capture_state_ != CaptureState::CAPTURE_STATE_CAPTURING)
    return false;
  // fb->timestamp is the esp_timer time when the driver started the frame. In 32 bit ms a frame
  // that started before ready wraps to a value above the time since ready, even after hours of idle.
  const uint32_t started_ms =
      static_cast<uint32_t>(fb->timestamp.tv_sec) * 1000U + static_cast<uint32_t>(fb->timestamp.tv_usec) / 1000U;
  const uint32_t now_ms = static_cast<uint32_t>(millis_64());
  if (started_ms - this->capture_ready_ms_ > now_ms - this->capture_ready_ms_)
    return true;
  this->end_capture_();
  return false;
}
// The state stays ENDED until a frame was delivered, so pending requests do not start a new capture.
void ESP32Camera::end_capture_() {
  this->capture_state_ = CaptureState::CAPTURE_STATE_ENDED;
  ESP_LOGV(TAG, "Capture end");
  this->capture_callback_.call(false);
}
// Called once the frame that ended a capture is delivered or lost, so a pending request starts a new capture
void ESP32Camera::finish_ended_capture_() {
  if (this->capture_state_ == CaptureState::CAPTURE_STATE_ENDED)
    this->capture_state_ = CaptureState::CAPTURE_STATE_IDLE;
}
void ESP32Camera::on_shutdown() { this->cancel_capture_(); }
#endif  // USE_ESP32_CAMERA_CAPTURE
void ESP32Camera::framebuffer_task(void *pv) {
  ESP32Camera *that = (ESP32Camera *) pv;
  while (true) {
    camera_fb_t *framebuffer = esp_camera_fb_get();
    xQueueSend(that->framebuffer_get_queue_, &framebuffer, portMAX_DELAY);
    // Only wake the main loop if there's a pending request to consume the frame
    if (that->has_requested_image_()) {
      App.wake_loop_threadsafe();
    }
    // return is no-op for config with 1 fb
    xQueueReceive(that->framebuffer_return_queue_, &framebuffer, portMAX_DELAY);
    // The driver is being stopped and its frames are about to go away
    if (that->task_state_.load() == FramebufferTaskState::FRAMEBUFFER_TASK_STATE_STOPPING)
      break;
    esp_camera_fb_return(framebuffer);
  }
  that->task_state_.store(FramebufferTaskState::FRAMEBUFFER_TASK_STATE_STOPPED);
  App.wake_loop_threadsafe();
  vTaskDelete(nullptr);
}

/* ---------------- ESP32CameraImageReader class ----------- */
void ESP32CameraImageReader::set_image(std::shared_ptr<camera::CameraImage> image) {
  this->image_ = std::static_pointer_cast<ESP32CameraImage>(image);
  this->offset_ = 0;
}
size_t ESP32CameraImageReader::available() const {
  if (!this->image_)
    return 0;

  return this->image_->get_data_length() - this->offset_;
}
void ESP32CameraImageReader::return_image() { this->image_.reset(); }
void ESP32CameraImageReader::consume_data(size_t consumed) { this->offset_ += consumed; }
uint8_t *ESP32CameraImageReader::peek_data_buffer() { return this->image_->get_data_buffer() + this->offset_; }

/* ---------------- ESP32CameraImage class ----------- */
ESP32CameraImage::ESP32CameraImage(camera_fb_t *buffer, uint8_t requesters)
    : buffer_(buffer), requesters_(requesters) {}

camera_fb_t *ESP32CameraImage::get_raw_buffer() { return this->buffer_; }
uint8_t *ESP32CameraImage::get_data_buffer() { return this->buffer_->buf; }
size_t ESP32CameraImage::get_data_length() { return this->buffer_->len; }
bool ESP32CameraImage::was_requested_by(camera::CameraRequester requester) const {
  return (this->requesters_ & (1 << requester)) != 0;
}

}  // namespace esphome::esp32_camera

#endif
