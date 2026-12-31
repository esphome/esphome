// RP2350 indexed scanout. Panel timings adapted from Pimoroni (MIT, see LICENSE.txt).
#ifdef USE_RP2
#include "mipi_rgb.h"
#include "fixed_palette.h"
#ifdef USE_MIPI_RGB_LVGL_PALETTE
#include "lvgl_palette.h"
#endif
#include <hardware/clocks.h>
#include <hardware/dma.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace esphome::mipi_rgb {
namespace {
constexpr int WIDTH = 480;
constexpr int HEIGHT = 480;
constexpr uint32_t MAX_WAIT_US = 26000;  // Just over one 40.6 Hz Presto frame.
constexpr uint TIMING_BITS = 13;
constexpr uint TIMING_WORDS = (1u << TIMING_BITS) / sizeof(uint32_t);

#ifdef USE_MIPI_RGB_BAYER
constexpr bool DITHER = true;
#else
constexpr bool DITHER = false;
#endif

}  // namespace

// Keep all claims together so a partial setup and a missing first frame
// can use the same cleanup without resetting unrelated PIO or DMA users.
class MipiRgb::Scanout final {
 public:
  PioProgram sync{}, colour{}, index{};
  // PIO1 flag 4 synchronises each line and flag 1 records the first completed frame.
  // Only the CPU touches PSRAM. DMA reads SRAM continuously, even during flash writes.
  alignas(4) inline static uint8_t scan_buffer[WIDTH * HEIGHT];
  alignas(1u << TIMING_BITS) inline static uint32_t timings[TIMING_WORDS];
  alignas(1024) inline static uint32_t palette[256];
  inline static const uint8_t *rows[HEIGHT + 1];  // A null address stops the chain in vertical blanking.

  static uint8_t indexed_colour(uint32_t key, int x, int y) {
#ifndef USE_MIPI_RGB_LVGL_PALETTE
    return fixed::index<DITHER>(key, x, y);
#else
    static adaptive::IndexCache<DITHER> cache;
    return cache.index(palette, key, x, y);
#endif
  }
  bool is_running() const { return this->running_; }
  int current_row() const {
    const uintptr_t cursor = dma_hw->ch[this->row_dma_].read_addr;
    return static_cast<int>((cursor - reinterpret_cast<uintptr_t>(rows)) / sizeof(rows[0])) - 1;
  }

  bool initialise(uint data_pin, uint sync_pin, uint de_pin, uint clock_pin, float divider) {
    if (pio_get_gpio_base(pio1) != 0)
      return false;

    this->sync_sm_ = pio_claim_unused_sm(pio1, false);
    this->pixel_sm_ = pio_claim_unused_sm(pio1, false);
    this->timing_dma_ = dma_claim_unused_channel(false);
    this->restart_dma_ = dma_claim_unused_channel(false);
    this->row_dma_ = dma_claim_unused_channel(false);
    this->pixel_dma_ = dma_claim_unused_channel(false);
    this->index_sm_ = pio_claim_unused_sm(pio1, false);
    this->address_dma_ = dma_claim_unused_channel(false);
    this->colour_dma_ = dma_claim_unused_channel(false);
    if (this->sync_sm_ < 0 || this->pixel_sm_ < 0 || this->index_sm_ < 0 || this->timing_dma_ < 0 ||
        this->restart_dma_ < 0 || this->row_dma_ < 0 || this->pixel_dma_ < 0 || this->address_dma_ < 0 ||
        this->colour_dma_ < 0)
      return false;

    this->sync_offset_ = pio_add_program(pio1, this->sync.program);
    this->pixel_offset_ = pio_add_program(pio1, this->colour.program);
    this->index_offset_ = pio_add_program(pio1, this->index.program);
    if (this->sync_offset_ < 0 || this->pixel_offset_ < 0 || this->index_offset_ < 0)
      return false;

    auto pixel_config = this->colour.get_default_config(this->pixel_offset_);
    sm_config_set_out_pins(&pixel_config, data_pin, 16);
    sm_config_set_sideset_pins(&pixel_config, de_pin);
    sm_config_set_fifo_join(&pixel_config, PIO_FIFO_JOIN_TX);
    sm_config_set_out_shift(&pixel_config, true, true, 32);
    sm_config_set_in_shift(&pixel_config, false, false, 32);
    sm_config_set_clkdiv(&pixel_config, divider / 2.0f);
    if (pio_sm_init(pio1, this->pixel_sm_, this->pixel_offset_, &pixel_config) != PICO_OK)
      return false;

    auto sync_config = this->sync.get_default_config(this->sync_offset_);
    sm_config_set_out_pins(&sync_config, sync_pin, 2);
    sm_config_set_sideset_pins(&sync_config, clock_pin);
    sm_config_set_fifo_join(&sync_config, PIO_FIFO_JOIN_TX);
    sm_config_set_out_shift(&sync_config, false, true, 32);
    sm_config_set_clkdiv(&sync_config, divider);
    if (pio_sm_init(pio1, this->sync_sm_, this->sync_offset_, &sync_config) != PICO_OK)
      return false;

    auto index_config = this->index.get_default_config(this->index_offset_);
    sm_config_set_out_shift(&index_config, true, true, 32);
    sm_config_set_in_shift(&index_config, false, true, 10);
    if (pio_sm_init(pio1, this->index_sm_, this->index_offset_, &index_config) != PICO_OK)
      return false;
    return pio_sm_set_consecutive_pindirs(pio1, this->pixel_sm_, data_pin, 16, true) == PICO_OK &&
           pio_sm_set_consecutive_pindirs(pio1, this->pixel_sm_, de_pin, 1, true) == PICO_OK &&
           pio_sm_set_consecutive_pindirs(pio1, this->sync_sm_, sync_pin, 2, true) == PICO_OK &&
           pio_sm_set_consecutive_pindirs(pio1, this->sync_sm_, clock_pin, 1, true) == PICO_OK;
  }

  void release() {
    const auto machines = {this->sync_sm_, this->pixel_sm_, this->index_sm_};
    const auto channels = {this->timing_dma_, this->restart_dma_, this->row_dma_,
                           this->pixel_dma_,  this->address_dma_, this->colour_dma_};
    if (this->running_) {
      this->running_ = false;
      for (int sm : machines) {
        if (sm >= 0)
          pio_sm_set_enabled(pio1, sm, false);
      }
      // Ignore both chain triggers and writes to trigger aliases before aborting any channel.
      for (int channel : channels) {
        if (channel >= 0)
          hw_clear_bits(&dma_hw->ch[channel].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
      }
      for (int channel : channels) {
        if (channel >= 0)
          dma_channel_cleanup(channel);
      }
      pio_interrupt_clear(pio1, 4);
      pio_interrupt_clear(pio1, 1);
    }
    if (this->index_offset_ >= 0)
      pio_remove_program(pio1, this->index.program, this->index_offset_);
    if (this->pixel_offset_ >= 0)
      pio_remove_program(pio1, this->colour.program, this->pixel_offset_);
    if (this->sync_offset_ >= 0)
      pio_remove_program(pio1, this->sync.program, this->sync_offset_);
    for (int channel : channels) {
      if (channel >= 0)
        dma_channel_unclaim(channel);
    }
    for (int sm : machines) {
      if (sm >= 0)
        pio_sm_unclaim(pio1, sm);
    }
    *this = Scanout{};
  }

  void start() {
    pio_interrupt_clear(pio1, 4);
    pio_interrupt_clear(pio1, 1);
    pio_sm_put(pio1, this->pixel_sm_, WIDTH - 1);
    pio_sm_exec(pio1, this->pixel_sm_, pio_encode_out(pio_y, 32));
    this->start_lookup_();

    // Each line transfer chains to the next row pointer.
    auto data = dma_channel_get_default_config(this->pixel_dma_);
    channel_config_set_dreq(&data, pio_get_dreq(pio1, this->index_sm_, true));
    channel_config_set_chain_to(&data, this->row_dma_);
    dma_channel_configure(this->pixel_dma_, &data, &pio1->txf[this->index_sm_], nullptr, WIDTH / 4, false);

    auto row = dma_channel_get_default_config(this->row_dma_);
    dma_channel_configure(this->row_dma_, &row, &dma_hw->ch[this->pixel_dma_].al3_read_addr_trig, rows, 1, false);

    // Timing completion rewinds the row list and restarts the timing
    // channel, whose read address has already wrapped.
    auto timing = dma_channel_get_default_config(this->timing_dma_);
    channel_config_set_ring(&timing, false, TIMING_BITS);
    channel_config_set_dreq(&timing, pio_get_dreq(pio1, this->sync_sm_, true));
    channel_config_set_chain_to(&timing, this->restart_dma_);
    dma_channel_configure(this->timing_dma_, &timing, &pio1->txf[this->sync_sm_], timings, TIMING_WORDS, false);

    auto restart = dma_channel_get_default_config(this->restart_dma_);
    channel_config_set_read_increment(&restart, false);
    channel_config_set_chain_to(&restart, this->timing_dma_);
    dma_channel_configure(this->restart_dma_, &restart, &dma_hw->ch[this->row_dma_].al3_read_addr_trig,
                          &this->row_start_, 1, true);
    pio_enable_sm_mask_in_sync(pio1, (1u << this->sync_sm_) | (1u << this->pixel_sm_));
    this->running_ = true;
  }

 private:
  void start_lookup_() {
    pio_sm_put(pio1, this->index_sm_, reinterpret_cast<uintptr_t>(palette) >> 10);
    pio_sm_exec(pio1, this->index_sm_, pio_encode_out(pio_y, 32));

    // Each palette read releases the next address only after the pixel
    // FIFO has accepted the colour.
    auto colour = dma_channel_get_default_config(this->colour_dma_);
    channel_config_set_read_increment(&colour, false);
    channel_config_set_dreq(&colour, pio_get_dreq(pio1, this->pixel_sm_, true));
    channel_config_set_chain_to(&colour, this->address_dma_);
    dma_channel_configure(this->colour_dma_, &colour, &pio1->txf[this->pixel_sm_], nullptr, 1, false);
    auto address = dma_channel_get_default_config(this->address_dma_);
    channel_config_set_read_increment(&address, false);
    channel_config_set_dreq(&address, pio_get_dreq(pio1, this->index_sm_, false));
    dma_channel_configure(this->address_dma_, &address, &dma_hw->ch[this->colour_dma_].al3_read_addr_trig,
                          &pio1->rxf[this->index_sm_], 1, true);
    pio_sm_set_enabled(pio1, this->index_sm_, true);
  }
  const uint8_t **row_start_{rows};
  bool running_{false};
  int sync_sm_{-1}, pixel_sm_{-1};
  int timing_dma_{-1}, restart_dma_{-1}, row_dma_{-1}, pixel_dma_{-1};
  int sync_offset_{-1}, pixel_offset_{-1};
  int index_sm_{-1}, index_offset_{-1}, address_dma_{-1}, colour_dma_{-1};
};

MipiRgb::Scanout MipiRgb::scanout;

void MipiRgb::set_pio_programs(PioProgram sync, PioProgram colour, PioProgram index) {
  scanout.sync = sync;
  scanout.colour = colour;
  scanout.index = index;
}

void MipiRgb::dirty_rows_(int top, int end) {
  if (this->dirty_end_ == 0)
    this->enable_loop();
  this->dirty_top_ = std::min(this->dirty_top_, top);
  this->dirty_end_ = std::max(this->dirty_end_, end);
}

void MipiRgb::flush_dirty_() {
  if (this->dirty_end_ == 0 || this->staging_ == nullptr)
    return;

  // Budget 35 us per row plus 500 us for jitter, based on Presto measurements.
  // The DMA cursor leads the panel slightly. Allow for FIFO prefetch and
  // copy time, but never wait indefinitely for a safe scanline window.
  if (scanout.is_running()) {
    const uint line_clocks = WIDTH + this->hsync_front_porch_ + this->hsync_pulse_width_ + this->hsync_back_porch_;
    const uint line_us = line_clocks * 1000000ULL / this->pclk_frequency_;
    const int margin = ((this->dirty_end_ - this->dirty_top_) * 35 + 500 + line_us - 1) / line_us;
    const int row = scanout.current_row();
    // Allow three rows for DMA prefetch. At the end of the row list we are in blanking.
    const bool safe = row == HEIGHT || (row >= 0 && row + margin < this->dirty_top_) ||
                      (row >= this->dirty_end_ + 3 && HEIGHT - row + this->dirty_top_ > margin);
    if (!safe && this->deferred_at_ == 0) {
      this->deferred_at_ = time_us_32();
      // A normal 16 ms loop can miss blanking. Let other components run between checks.
      this->scan_wait_.start();
    }
    if (!safe && time_us_32() - this->deferred_at_ < MAX_WAIT_US) {
      return;  // Defer without marking the display idle or losing dirty rows.
    }
    // Fall back to copying after the deadline so a missed window cannot starve LVGL.
    this->scan_wait_.stop();
    this->deferred_at_ = 0;
  }
  const int offset = this->dirty_top_ * WIDTH;
  memcpy(Scanout::scan_buffer + offset, this->staging_ + offset, (this->dirty_end_ - this->dirty_top_) * WIDTH);
  this->dirty_top_ = HEIGHT;
  this->dirty_end_ = 0;
  this->disable_loop();
}

void MipiRgb::draw_pixel_at(int x, int y, Color color) {
  if (this->staging_ == nullptr || this->is_point_clipped(x, y))
    return;
  this->rotate_(x, y);
  if (unsigned(x) >= WIDTH || unsigned(y) >= HEIGHT)
    return;
  this->staging_[y * WIDTH + x] = Scanout::indexed_colour(display::ColorUtil::color_to_565(color), x, y);
  this->dirty_rows_(y, y + 1);
}

void MipiRgb::fill(Color color) {
  if (this->staging_ == nullptr)
    return;
  if (this->is_clipping()) {
    display::Display::fill(color);
    return;
  }
  const auto key = display::ColorUtil::color_to_565(color);
  // A solid fill repeats at most four distinct rows.
  const int period = DITHER ? 4 : 1;
  for (int y = 0; y < period; y++) {
    uint8_t line[WIDTH];
    for (int x = 0; x < WIDTH; x++)
      line[x] = Scanout::indexed_colour(key, x, y);
    for (int row = y; row < HEIGHT; row += period)
      memcpy(this->staging_ + row * WIDTH, line, WIDTH);
  }
  this->dirty_rows_(0, HEIGHT);
}

void MipiRgb::draw_pixels_internal(int x, int y, int w, int h, const uint8_t *ptr, display::ColorBitness bitness,
                                   bool big_endian, int x_offset, int y_offset, int x_pad) {
  if (this->staging_ == nullptr || ptr == nullptr || w <= 0 || h <= 0 || x_offset < 0 || y_offset < 0 || x_pad < 0)
    return;
  if (bitness != display::COLOR_BITNESS_565 || !big_endian || this->is_clipping() || x < 0 || y < 0 || x > WIDTH - w ||
      y > HEIGHT - h || this->rotation_ != display::DISPLAY_ROTATION_0_DEGREES) {
    display::Display::draw_pixels_internal(x, y, w, h, ptr, bitness, big_endian, x_offset, y_offset, x_pad);
    return;
  }

  const size_t stride = size_t(x_offset) + w + x_pad;
  for (int row = y; row < y + h; row++) {
    const auto *src = ptr + 2 * ((row - y + y_offset) * stride + x_offset);
    // Convert in SRAM and write each span to PSRAM in a single copy.
    alignas(4) static uint8_t line[WIDTH];
    constexpr int period = DITHER ? 4 : 1;
    uint32_t previous[4] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    for (int col = x; col < x + w; col++, src += 2) {
      const uint32_t key = (uint32_t(src[0]) << 8) | src[1];
      auto &last = previous[col % period];
      line[col] = key == last ? line[col - period] : Scanout::indexed_colour(key, col, row);
      last = key;
    }
    memcpy(this->staging_ + row * WIDTH + x, line + x, w);
  }
  this->dirty_rows_(y, y + h);
}

void MipiRgb::common_setup_() {
#ifndef RP2350_PSRAM_CS
  this->mark_failed(LOG_STR("RP2350 board lacks PSRAM support"));
#else
  this->staging_ = static_cast<uint8_t *>(pmalloc(sizeof(Scanout::scan_buffer)));
  if (this->staging_ == nullptr) {
    this->mark_failed(LOG_STR("Cannot allocate 225 KiB PSRAM for indexed display"));
    return;
  }

  const uint first_line = this->vsync_pulse_width_ + this->vsync_back_porch_;
  const uint frame_lines = first_line + HEIGHT + this->vsync_front_porch_;
  // The shared pin table stores the high byte first, least significant bit first.
  const uint data_pin = this->data_pins_[7]->get_pin();
  const uint sync_pin = this->hsync_pin_->get_pin();
  const uint de_pin = this->de_pin_->get_pin();
  const uint clock_pin = this->pclk_pin_->get_pin();
  // Sync takes two instructions per pixel, colour output takes four.
  // Quantise the two dividers together to keep them in lockstep.
  const uint ticks = (uint64_t(clock_get_hz(clk_sys)) * 64 + this->pclk_frequency_ / 2) / this->pclk_frequency_;
  if (ticks < 256 || !scanout.initialise(data_pin, sync_pin, de_pin, clock_pin, ticks / 128.0f)) {
    scanout.release();
    free(this->staging_);  // NOLINT(cppcoreguidelines-no-malloc): Arduino-Pico pmalloc uses free.
    this->staging_ = nullptr;
    this->mark_failed(LOG_STR("Cannot initialise RGB clock, PIO1 or DMA"));
    return;
  }
  for (uint i = 0; i < 256; i++) {
#ifdef USE_MIPI_RGB_LVGL_PALETTE
    Scanout::palette[i] = uint32_t(this->palette_[i]) << 16;
#else
    Scanout::palette[i] = uint32_t(fixed::colour(i)) << 16;
#endif
  }
  for (int y = 0; y < HEIGHT; y++)
    Scanout::rows[y] = Scanout::scan_buffer + y * WIDTH;
  // DMA wraps the timing table on an 8 KiB boundary. Split pixel
  // intervals to fill the ring without changing any line length.
  const uint split_lines = TIMING_WORDS - 4 * frame_lines;
  auto *out = Scanout::timings;
  for (uint y = 0; y < frame_lines; y++) {
    const uint32_t vsync = uint32_t(y >= this->vsync_pulse_width_) << 31;
    auto phase = [&](bool hsync, uint clocks, uint instruction = pio_encode_nop()) {
      *out++ = vsync | (uint32_t(hsync) << 30) | ((clocks - 3) << 16) | pio_encode_sideset(1, 1) | instruction;
    };
    const bool visible = y >= first_line && y < first_line + HEIGHT;
    phase(true, this->hsync_front_porch_);
    phase(false, this->hsync_pulse_width_);
    phase(true, this->hsync_back_porch_, visible ? pio_encode_irq_set(false, 4) : pio_encode_nop());
    const uint end = y == first_line + HEIGHT ? pio_encode_irq_set(false, 1) : pio_encode_nop();
    if (visible && y < first_line + split_lines) {
      phase(true, WIDTH / 2);
      phase(true, WIDTH / 2, end);
    } else {
      phase(true, WIDTH, end);
    }
  }
  for (auto *pin : this->data_pins_)
    pio_gpio_init(pio1, pin->get_pin());
  for (uint pin : {sync_pin, sync_pin + 1, de_pin, clock_pin})
    pio_gpio_init(pio1, pin);
  if (this->pclk_inverted_)
    gpio_set_outover(clock_pin, GPIO_OVERRIDE_INVERT);

  this->fill(Color::BLACK);
  if (this->show_test_card_)
    this->update();
  this->flush_dirty_();
  scanout.start();
  const uint line_clocks = WIDTH + this->hsync_front_porch_ + this->hsync_pulse_width_ + this->hsync_back_porch_;
  const uint32_t frame_ms = 1 + uint64_t(line_clocks) * frame_lines * 1000 / this->pclk_frequency_;
  this->set_timeout("frame_sync", 2 * frame_ms, [this]() {
    if (pio_interrupt_get(pio1, 1))
      return;
    this->on_shutdown();
    this->mark_failed(LOG_STR("No RGB frame sync"));
  });
#endif  // RP2350_PSRAM_CS
}

void MipiRgb::on_shutdown() {
  if (this->staging_ == nullptr)
    return;
  this->cancel_timeout("frame_sync");
  this->scan_wait_.stop();
  scanout.release();
  for (auto *pin : this->data_pins_)
    gpio_init(pin->get_pin());
  for (auto *pin : {this->hsync_pin_, this->vsync_pin_, this->de_pin_, this->pclk_pin_})
    gpio_init(pin->get_pin());
  free(this->staging_);  // NOLINT(cppcoreguidelines-no-malloc): Arduino-Pico pmalloc uses free.
  this->staging_ = nullptr;
}

}  // namespace esphome::mipi_rgb
#endif  // USE_RP2
