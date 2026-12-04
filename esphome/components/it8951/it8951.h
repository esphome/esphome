#pragma once

#include <cstddef>
#include <utility>
#include <vector>

#include "esphome/components/display/display.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "it8951_defs.h"
#include "it8951_pixels.h"

namespace esphome::it8951 {

using namespace display;

namespace testing {
class IT8951Access;
}  // namespace testing

// Steps of the controller state machine. A step does all of its SPI work at once: every transaction waits for HW_RDY
// itself and takes microseconds. Only the long waits span loop passes: the reset and boot delays, a busy controller,
// the buffered transfer and the waveform.
enum class Step : uint8_t {
  STEP_IDLE,
  // Startup, and recovery after a hardware reset
  STEP_RESET_RELEASE,     // reset pin back high, then give the ROM time to boot
  STEP_BOOT,              // run the controller
  STEP_DEV_INFO_REQUEST,  // packed write mode, then ask for DevInfo
  STEP_DEV_INFO,          // read and check DevInfo, set VCOM
  STEP_TEMPERATURE,       // force the temperature that picks the waveform tables
  STEP_READY,             // switch to the configured SPI speed; updates can start
  // Presenting what is in image memory
  STEP_WAKE,           // bring the controller out of sleep
  STEP_TRANSFER,       // buffered only: stream the update area into image memory
  STEP_CLEAN,          // drive every pixel to the background level with a full-screen GC16
  STEP_CLEAN_RESTORE,  // put back the display registers the clean pass changed
  STEP_DISPLAY,        // start the waveform for the update area
  STEP_SLEEP,          // put the controller to sleep (sleep_when_done)
  STEP_FINISH,
  // Shutdown
  STEP_SHUTDOWN_SLEEP,
  STEP_SHUTDOWN_DONE,
};

// What the current step waits for in LUTAFSR, the display engine status, before it runs.
enum class WaveformWait : uint8_t {
  WAVEFORM_WAIT_NONE,
  WAVEFORM_WAIT_IDLE,      // no waveform running: one read of 0
  WAVEFORM_WAIT_STARTED,   // a waveform was just sent: non-zero for a short while, then FINISHED
  WAVEFORM_WAIT_FINISHED,  // several reads of 0 in a row, since it also reads 0 before a waveform starts
};

// A request to show image memory on the panel. A request made while another one waits is merged into it.
struct PresentRequest {
  UpdateMode mode{UPDATE_MODE_NONE};  // UPDATE_MODE_NONE: the driver picks
  bool pending : 1 {false};
  bool render : 1 {false};     // run the display's writer (lambda or pages) first
  bool full : 1 {false};       // the whole screen, not only what changed
  bool clean : 1 {false};      // first drive every pixel to the background level
  bool committed : 1 {false};  // asked for by resume or refresh: runs even if paused again before it starts
};

// Controller state machine shared by the buffered and direct-draw classes.
class IT8951Display : public Display,
                      public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW, spi::CLOCK_PHASE_LEADING,
                                            spi::DATA_RATE_2MHZ> {
 public:
  IT8951Display(const char *name, uint16_t width, uint16_t height) : name_(name), width_(width), height_(height) {}

  // --- Component lifecycle ---
  void setup() override;
  void loop() override;
  void dump_config() override;
  bool teardown() override;
  void on_powerdown() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

  // --- Config setters (called from generated code) ---
  void set_reset_pin(GPIOPin *pin) { this->reset_pin_ = pin; }
  void set_busy_pin(GPIOPin *pin) { this->busy_pin_ = pin; }
  void set_enable_pins(std::vector<GPIOPin *> pins) { this->enable_pins_ = std::move(pins); }
  void set_reset_duration(uint32_t ms) { this->reset_duration_ = ms; }
  void set_full_update_every(uint8_t n) {
    this->full_update_every_ = n;
    // The first update is a full one, so a freshly booted panel gets a clean GC16 before any fast updates
    this->partial_update_count_ = n;
  }
  void set_invert_colors(bool invert_colors) { this->invert_colors_ = invert_colors; }
  void set_sleep_when_done(bool s) { this->sleep_when_done_ = s; }
  void set_vcom(uint16_t vcom_mv) { this->vcom_ = vcom_mv; }
  void set_vcom_register(uint16_t selector) { this->vcom_register_ = selector; }
  void set_force_temperature(int16_t celsius) {
    this->force_temperature_ = celsius;
    this->force_temperature_set_ = true;
  }
  void set_use_legacy_dpy_area(bool use) { this->use_legacy_dpy_area_ = use; }
  // Pixel format: true = 4bpp grayscale, false = packed 1bpp monochrome.
  void set_grayscale(bool g) { this->grayscale_ = g; }
  // Monochrome only: ordered-dither pale colours (true) vs a hard 50% threshold.
  void set_dithering(bool d) { this->dithering_ = d; }
  void set_update_mode(uint16_t m) { this->default_update_mode_ = static_cast<UpdateMode>(m); }
  void set_transform(uint8_t t) {
    this->transform_ = t;
    this->update_effective_transform_();
  }
  void set_rotation(DisplayRotation rotation) override {
    Display::set_rotation(rotation);
    this->update_effective_transform_();
  }

  // --- Display API ---
  void update() override;
  // Presents with the given waveform; UPDATE_MODE_NONE lets the driver pick, as update() does.
  void update_mode(UpdateMode mode);

  // --- Deferred presentation ---
  // Only a waveform changes what the panel shows. While paused, presenting is held back: drawing goes on, into image
  // memory (direct draw) or the framebuffer, and the panel keeps showing the previous frame. Update requests made
  // meanwhile are kept, merged into one, and resuming presents them, even if paused again before that present
  // starts, so resume then pause presents the frame and holds what comes after. A mode given to resume replaces the
  // one they asked for, which is how a caller picks the waveform (DU for a tap, GC16 for a page) when LVGL made the
  // request.
  // With direct draw, image memory holds part of the old frame and part of the new one until the composition is
  // done: the large panels have no room for a second frame.
  void set_refresh_paused(bool paused, UpdateMode mode = UPDATE_MODE_NONE);
  bool is_refresh_paused() const { return this->paused_; }
  // Presents the whole screen and ends any pause, without rendering; like resume, a pause right after does not hold it
  // back. With direct draw nothing is sent, so the panel shows image memory; the buffered class sends its framebuffer
  // first. UPDATE_MODE_NONE means GC16.
  // `clean` first drives every pixel to the background level (white, or black with invert_colors) with a full-screen
  // GC16 in 1bpp mode, whatever image memory holds and without changing it, so that a fast waveform then shows the
  // frame without a ghost of the previous one.
  void refresh_now(UpdateMode mode, bool clean = false);

  DisplayType get_display_type() override { return this->grayscale_ ? DISPLAY_TYPE_GRAYSCALE : DISPLAY_TYPE_BINARY; }
  void clear() override { this->fill(Color::WHITE); }
  int get_width() override { return (this->effective_transform_ & TRANSFORM_SWAP_XY) ? this->height_ : this->width_; }
  int get_height() override { return (this->effective_transform_ & TRANSFORM_SWAP_XY) ? this->width_ : this->height_; }
  bool pixel_axes_swapped() const override { return this->effective_transform_ & TRANSFORM_SWAP_XY; }

 protected:
  // clang-tidy compiles the host tests without USE_HOST, so the friend is unconditional
  friend class testing::IT8951Access;
  int get_height_internal() override { return this->height_; }
  int get_width_internal() override { return this->width_; }

  // --- Coordinates and the area to present ---
  void update_effective_transform_();
  // Maps display coordinates to native panel coordinates.
  void apply_transform_(int &x, int &y) const;
  void reset_dirty_region_();
  void mark_all_dirty_() { this->expand_dirty_region_(0, 0, this->width_, this->height_); }
  // Grows the area to present to include [x_low, x_high) x [y_low, y_high), in native coordinates.
  void expand_dirty_region_(int x_low, int y_low, int x_high, int y_high) {
    this->x_low_ = clamp_at_most(this->x_low_, x_low);
    this->y_low_ = clamp_at_most(this->y_low_, y_low);
    this->x_high_ = clamp_at_least(this->x_high_, x_high);
    this->y_high_ = clamp_at_least(this->y_high_, y_high);
  }
  PixelFormat pixel_format_() const { return {this->grayscale_, this->invert_colors_, this->dithering_}; }

  // --- State machine ---
  void run_(uint32_t now);
  bool controller_ready_(uint32_t now);
  bool poll_waveform_(uint32_t now);
  bool run_step_(uint32_t now);
  void wait_for_(WaveformWait wait, uint32_t now);
  void delay_(uint32_t now, uint32_t ms) { this->delay_until_ = now + ms; }
  void begin_reset_(uint32_t now);
  void recover_(uint32_t now);
  void stop_();
  void request_present_(UpdateMode mode, bool render, bool full, bool clean);
  bool start_present_(uint32_t now);
  bool prepare_present_(const PresentRequest &request);
  void to_first_present_step_(uint32_t now);
  void to_waveform_steps_(uint32_t now);
  bool step_dev_info_(uint32_t now);
  void step_ready_();
  bool step_transfer_(uint32_t now);
  bool step_clean_(uint32_t now);
  bool step_display_(uint32_t now);

  // --- Controller I/O ---
  // Every transaction waits for HW_RDY before it starts and again after its preamble, with a time limit; false means
  // the controller stayed busy and nothing more was sent.
  bool wait_ready_() const;
  bool transaction_(uint16_t preamble, const uint16_t *words, size_t count);
  bool command_(uint16_t cmd) { return this->transaction_(PACKET_TYPE_CMD, &cmd, 1); }
  bool write_words_(const uint16_t *words, size_t count) { return this->transaction_(PACKET_TYPE_WRITE, words, count); }
  bool write_word_(uint16_t word) { return this->write_words_(&word, 1); }
  bool write_reg_(uint16_t reg, uint16_t value);
  // Reads `count` words of data that the previous command prepared.
  bool read_words_(uint16_t *words, size_t count);
  bool read_reg_(uint16_t reg, uint16_t &value);
  bool display_area_(uint16_t x, uint16_t y, uint16_t w, uint16_t h, UpdateMode mode);
  // Opens a load of a rectangle into image memory. x and w are multiples of load_alignment().
  bool load_begin_(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
  // Starts a burst of pixel data into the open load; disable() ends it.
  bool data_begin_();
  // Bytes of one row of a load w pixels wide.
  uint16_t load_row_bytes_(uint16_t w) const { return this->grayscale_ ? w >> 1 : w >> 3; }
  // Loads a whole rectangle at once, row `r` coming from row(r).
  template<typename F> bool load_rows_(uint16_t x, uint16_t y, uint16_t w, uint16_t h, F &&row) {
    if (!this->load_begin_(x, y, w, h) || !this->data_begin_())
      return false;
    const uint16_t bytes = this->load_row_bytes_(w);
    for (uint16_t r = 0; r < h; r++) {
      App.feed_wdt();
      this->write_array(row(r), bytes);
    }
    this->disable();
    return this->command_(TCON_LD_IMG_END);
  }

  // --- Hooks for the buffered and direct-draw classes ---
  // True when an update streams pixel data from the ESP into image memory.
  virtual bool needs_transfer() const = 0;
  // Bytes of one row of the update area, in the wire format; only called when needs_transfer().
  virtual const uint8_t *transfer_row_data(uint16_t row) const = 0;
  // Called once the controller is ready, after startup and after each recovery.
  virtual void on_initialised() {}
  // Called while idle, before an update starts and before anything else can draw. False when the controller stopped
  // responding.
  virtual bool on_idle() { return true; }
  // True to stay busy until the waveform has finished, rather than going idle once it has started.
  virtual bool waits_for_waveform() const { return false; }

  // --- State ---
  HighFrequencyLoopRequester high_freq_;
  // GPIOs driven high during setup to power on the panel (empty if unused).
  std::vector<GPIOPin *> enable_pins_;
  const char *name_;
  GPIOPin *reset_pin_{nullptr};
  GPIOPin *busy_pin_{nullptr};
  uint32_t delay_until_{0};
  uint32_t busy_since_{0};
  uint32_t wait_started_at_{0};
  uint32_t present_started_at_{0};
  uint32_t partial_update_count_{0};
  uint32_t reset_duration_{10};
  // The data rate from the configuration; startup runs at SPI_PROBE_FREQUENCY until the controller answers.
  uint32_t configured_data_rate_{0};
  uint16_t width_;
  uint16_t height_;
  uint16_t img_buf_addr_l_{0};
  uint16_t img_buf_addr_h_{0};
  // The area being presented, and the row the transfer has reached
  uint16_t area_x_{0};
  uint16_t area_y_{0};
  uint16_t area_w_{0};
  uint16_t area_h_{0};
  uint16_t transfer_row_{0};
  // Bounding box of what was drawn since the last present, in native coordinates
  uint16_t x_low_{0};
  uint16_t y_low_{0};
  uint16_t x_high_{0};
  uint16_t y_high_{0};
  // Display registers the clean pass changes and puts back
  uint16_t clean_saved_up1sr_{0};
  uint16_t clean_saved_bgvr_{0};
  uint16_t vcom_{2300};
  uint16_t vcom_register_{I80_CMD_VCOM_WRITE};
  int16_t force_temperature_{DEFAULT_FORCE_TEMP_C};
  UpdateMode default_update_mode_{UPDATE_MODE_NONE};
  UpdateMode active_mode_{UPDATE_MODE_NONE};
  PresentRequest request_{};
  Step step_{Step::STEP_IDLE};
  WaveformWait wait_{WaveformWait::WAVEFORM_WAIT_NONE};
  // Reads left: start polls for STARTED, zero reads for FINISHED
  uint8_t wait_count_{0};
  uint8_t transform_{0};
  uint8_t effective_transform_{0};
  uint8_t full_update_every_{1};
  uint8_t recovery_attempts_{0};
  uint8_t dev_info_attempts_{0};
  bool initialised_{false};
  // TCON_SLEEP was sent and the controller has not been woken since; register reads are frozen until it is.
  bool asleep_{false};
  bool paused_{false};
  bool busy_waiting_{false};
  bool active_clean_{false};
  bool force_temperature_set_{false};
  bool use_legacy_dpy_area_{false};
  bool invert_colors_{false};
  bool sleep_when_done_{false};
  bool grayscale_{true};
  bool dithering_{true};
};

// --- Buffered variant ---------------------------------------------------------
// Draws into a framebuffer on the ESP, held in the wire format, and streams the changed area to the controller on
// each update. Needed by writers that draw pixel by pixel (lambda, pages, test card).
class IT8951BufferedDisplay final : public IT8951Display {
 public:
  using IT8951Display::IT8951Display;

  void setup() override;
  void dump_config() override;
  void fill(Color color) override;
  void draw_pixel_at(int x, int y, Color color) override;

 protected:
  // Bulk blit for LVGL and images, straight into the framebuffer.
  void draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr, ColorBitness bitness,
                            bool big_endian, int x_offset, int y_offset, int x_pad) override;
  bool needs_transfer() const override { return true; }
  const uint8_t *transfer_row_data(uint16_t row) const override;

  bool rotate_coordinates_(int &x, int &y);
  // Writes a colour at native coordinates: a 4bpp nibble, or a (dithered) bit in monochrome.
  void write_pixel_native_(uint16_t x, uint16_t y, const Color &color) const;

  uint8_t *buffer_{nullptr};
  size_t buffer_length_{0};
  uint16_t row_width_{0};
};

// --- Direct-draw variant ------------------------------------------------------
// Writes each block LVGL draws straight into the controller's image memory, converted to the wire format, with no
// framebuffer on the ESP: about 1.25 MiB less on a 1872x1404 panel. Rotation and the panel transform are applied
// while packing each row, by walking the source in the matching order. Selected by 'direct_draw: true', which
// display.py accepts only when LVGL is the one writer.
class IT8951DirectDisplay final : public IT8951Display {
 public:
  IT8951DirectDisplay(const char *name, uint16_t width, uint16_t height, uint8_t *row_buffer)
      : IT8951Display(name, width, height), row_buf_(row_buffer) {}

  void dump_config() override;
  // Fills image memory, and the next update presents it. While an update runs, or the controller is starting, the
  // fill waits until it is free and runs before anything drawn after it.
  void fill(Color color) override;
  // Single pixels cannot be streamed; display.py never pairs this class with a per-pixel writer.
  void draw_pixel_at(int /*x*/, int /*y*/, Color /*color*/) override {}

 protected:
  void draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr, ColorBitness bitness,
                            bool big_endian, int x_offset, int y_offset, int x_pad) override;
  bool needs_transfer() const override { return false; }
  // Never called: nothing is streamed from the ESP during an update.
  const uint8_t *transfer_row_data(uint16_t /*row*/) const override { return nullptr; }
  void on_initialised() override;
  bool on_idle() override;
  // LVGL draws straight into image memory, so the next render must wait until the waveform has read it.
  bool waits_for_waveform() const override { return true; }

  // True when image memory can be written now (the controller is ready and no update uses it), after waking it.
  bool begin_write_();
  bool write_fill_(const Color &color);

  // One native row of the widest block, in the wire format (sized by display.py)
  uint8_t *row_buf_;
  // A fill asked for while image memory was in use (see fill())
  Color fill_color_{};
  bool fill_pending_{false};
  // Logged once, so a misconfigured panel does not flood the log on every flush
  bool alignment_warned_{false};
};

}  // namespace esphome::it8951
