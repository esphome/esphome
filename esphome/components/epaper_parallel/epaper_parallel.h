#pragma once

#ifdef USE_ESP32_VARIANT_ESP32S3

#include <array>
#include <atomic>

#include "esphome/components/display/display.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "frame_encoder.h"
#include "gray4_canvas.h"

#include <esp_lcd_panel_rgb.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace esphome::epaper_parallel {

enum class UpdateState : uint8_t {
  UPDATE_STATE_IDLE,
  UPDATE_STATE_POWERING_UP,
  UPDATE_STATE_RUNNING,
};

/// What every board shares: the image buffers, rendering, waveform passes, the update state machine, the LCD and its
/// bounce buffer callback. A subclass drives the panel's other control lines and its power.
class EPaperParallel : public display::Display {
 public:
  static constexpr size_t DATA_PIN_COUNT = 8;
  static constexpr size_t MAX_PASSES = 3;

  EPaperParallel(uint16_t width, uint16_t height) : width_(width), height_(height) {}

  void set_data_pins(const std::array<uint8_t, DATA_PIN_COUNT> &pins) { this->data_pins_ = pins; }
  void set_control_pins(uint8_t pclk, uint8_t sph, uint8_t ckv) {
    this->pclk_pin_ = pclk;
    this->sph_pin_ = sph;
    this->ckv_pin_ = ckv;
  }
  // TRANSFORM_MIRROR_X and TRANSFORM_MIRROR_Y bits, applied before the rotation
  void set_transform(uint8_t transform) {
    this->transform_ = transform;
    this->update_transform_();
  }
  void set_rotation(display::DisplayRotation rotation) override {
    Display::set_rotation(rotation);
    this->update_transform_();
  }
  void set_pixel_clock(uint32_t hz) { this->pixel_clock_ = hz; }
  void set_ckv_high_clocks(uint16_t clocks) { this->ckv_high_clocks_ = clocks; }
  void set_clear_frames(uint8_t frames) { this->clear_frames_ = frames; }
  void set_full_update_every(uint16_t count) { this->full_update_every_ = count; }

  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;
  // Finishes a running or queued update before the power is cut, as a refresh cut short leaves a faded image
  bool teardown() override;
  // Turns the panel outputs off if an update is still running after teardown
  void on_powerdown() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

  display::DisplayType get_display_type() override { return display::DisplayType::DISPLAY_TYPE_GRAYSCALE; }
  void fill(Color color) override;
  void draw_pixel_at(int x, int y, Color color) override;
  // From the configured size, as a touchscreen reads them before setup()
  int get_width() override { return this->canvas_.axes_swapped() ? this->height_ : this->width_; }
  int get_height() override { return this->canvas_.axes_swapped() ? this->width_ : this->height_; }
  bool pixel_axes_swapped() const override { return this->canvas_.axes_swapped(); }
  // Paper is white when cleared
  void clear() override { this->fill(display::COLOR_ON); }
  // Makes the next update clear the panel first
  void request_full_update() { this->updates_since_full_ = this->full_update_every_; }

 protected:
  // The LCD runs a 16-bit bus. The low byte carries 4 pixels, line 8 is CKV and line 9 an active-low control line,
  // driven inverted so that the idle level of the data lines leaves it high. A subclass may use the lines above.
  static constexpr size_t BUS_WIDTH = 16;
  static constexpr size_t CKV_DATA_LINE = 8;
  static constexpr size_t INVERTED_DATA_LINE = 9;
  static constexpr uint16_t CKV_BIT = 1 << CKV_DATA_LINE;
  static constexpr uint16_t INVERTED_BIT = 1 << INVERTED_DATA_LINE;

  // Puts the control lines into a known state, first thing in setup()
  virtual void setup_control() {}
  // Sets the sync, DE and upper data lines of the bus, and the line words below; returns the pin of the inverted
  // data line
  virtual uint8_t configure_bus(esp_lcd_rgb_panel_config_t &config) = 0;
  // Starts or ends the panel power; power_good() and power_failed() tell how a start went
  virtual void request_power(bool on) = 0;
  virtual bool power_good() const = 0;
  virtual bool power_failed() const { return false; }
  virtual void set_panel_outputs(bool on) = 0;
  // Called once the outputs are on, before the first frame of an update
  virtual void prepare_frames() {}
  virtual void dump_control_config() = 0;
  // Called last as the device powers down, also when setup() never ran
  virtual void powerdown_control() {}

  int get_width_internal() override { return this->width_; }
  int get_height_internal() override { return this->height_; }
  void draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr, display::ColorBitness bitness,
                            bool big_endian, int x_offset, int y_offset, int x_pad) override;
  void update_transform_();
  // The first pixel word of a line with CKV high. ckv_high_clocks is a multiple of 4, so it starts a group of the
  // 4 words the bounce buffer callback writes at a time.
  uint16_t ckv_start_word_() const { return this->line_words_ - this->ckv_high_clocks_; }

  static bool fill_bounce_buffer(esp_lcd_panel_handle_t panel, void *buf, int pos_px, int len_bytes, void *ctx);
  static bool on_frame_end(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *data, void *ctx);
  static void render_task(void *param);
  void render_lines_(uint8_t *out, int first_line, int lines);
  void start_render_();
  bool advance_phase_();
  void load_phase_();
  void start_update_();
  // Bytes in the image buffers, two pixels per byte
  size_t buffer_size_() const { return static_cast<size_t>(this->width_) * this->height_ / 2; }
  // shown is false when the update stopped part way, so the panel image is unknown
  void finish_update_(bool shown);
  // Frees what setup() allocated after it failed part way, and turns the panel supply off again
  void release_();
  // False while the LCD may still be clocking out a frame that timed out
  bool frame_ended_() const { return !this->frame_running_ || this->frame_done_.load() != 0; }

  // Set by configure_bus(). Bus words before the pixels of each line but the first, read 32 bits at a time.
  uint16_t line_prefix_words_{0};
  const uint32_t *line_prefix_{nullptr};
  // When set, every bus word of the first line, which then carries no pixels
  const uint32_t *first_line_{nullptr};
  // Bits set in every pixel word, and in those of the first line, in both halves of a 32-bit pair
  uint32_t pixel_bits_{0};
  uint32_t start_bits_{0};

  esp_lcd_panel_handle_t panel_{nullptr};
  // The image being drawn and the one on the panel, 4 bits per pixel in panel order
  uint8_t *buffer_{nullptr};
  uint8_t *previous_{nullptr};
  // Two frames of pixel bytes, one per bus word: the LCD sends one while the render tasks build the next.
  // The gate driver bits of each word are added when a frame is copied into a bounce buffer.
  uint8_t *frames_[2]{};
  // One render task per core, each building half of the lines
  TaskHandle_t render_tasks_[2]{};
  uint32_t pixel_clock_{20000000};
  // What each frame holds: the FrameEncoder::constant() it was rendered with
  uint32_t frame_contents_[2]{};
  uint32_t update_start_{0};
  uint32_t frame_start_{0};
  HighFrequencyLoopRequester high_freq_;
  std::atomic<uint8_t> frame_done_{0};
  std::atomic<uint8_t> next_ready_{0};
  std::atomic<uint8_t> renders_pending_{0};
  // An update asked for while one was running, done once it ends
  bool update_pending_{false};
  std::array<Pass, MAX_PASSES> passes_{};
  FrameEncoder encoder_;
  std::array<uint8_t, DATA_PIN_COUNT> data_pins_{};
  Gray4Canvas canvas_;
  uint16_t width_;
  uint16_t height_;
  uint16_t line_words_{0};
  uint16_t total_lines_{0};
  uint16_t ckv_high_clocks_{60};
  uint16_t full_update_every_{10};
  uint16_t updates_since_full_{0};
  uint16_t frame_count_{0};
  uint8_t pclk_pin_{0};
  uint8_t sph_pin_{0};
  uint8_t ckv_pin_{0};
  uint8_t clear_frames_{8};
  uint8_t transform_{0};
  uint8_t pass_index_{0};
  uint8_t phase_index_{0};
  uint8_t pass_count_{0};
  // Read by the bounce buffer callback
  volatile uint8_t front_{0};
  uint8_t back_{0};
  // The previous image is all white, so the render reads only the new one
  bool old_white_{false};
  bool frame_running_{false};
  bool have_next_{false};
  UpdateState state_{UpdateState::UPDATE_STATE_IDLE};
};

}  // namespace esphome::epaper_parallel
#endif  // USE_ESP32_VARIANT_ESP32S3
