#ifdef USE_ESP32_VARIANT_ESP32S3
#include "epaper_parallel.h"

#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/gpio_pin.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <esp_attr.h>
#include <esp_lcd_panel_ops.h>
#include <esp_rom_gpio.h>
#include <hal/lcd_periph.h>

namespace esphome::epaper_parallel {

ESPHOME_LOG_TAG(TAG, "epaper_parallel");

// The LCD peripheral runs a 16-bit bus: the low byte carries 4 pixels, the high byte the gate driver clocks
static constexpr size_t BUS_WIDTH = 16;
static constexpr size_t CKV_DATA_LINE = 8;
static constexpr size_t STV_DATA_LINE = 9;
static constexpr uint16_t CKV_BIT = 1 << CKV_DATA_LINE;
// STV is active low and the output is inverted, so the idle level of the data lines leaves it high
static constexpr uint16_t STV_BIT = 1 << STV_DATA_LINE;
// Lines before the first row: STV with one gate clock, then one more gate clock
static constexpr uint16_t PREFIX_LINES = 2;
// Lines after the last row, with no-op data, so the gate driver clocks the last row out
static constexpr uint16_t SUFFIX_LINES = 2;
static constexpr uint16_t BOUNCE_LINES = 16;
static constexpr uint32_t LE_CLOCKS = 4;
static constexpr uint32_t BACK_PORCH_CLOCKS = 4;
static constexpr uint32_t FRONT_PORCH_CLOCKS = 12;
static constexpr uint8_t COMMAND_DARKEN = 1;
static constexpr uint8_t COMMAND_LIGHTEN = 2;
static constexpr size_t PHASE_BYTES = 64;
// A frame takes about 10 ms; one that has not finished by then never will
static constexpr uint32_t FRAME_TIMEOUT_MS = 1000;

void EPaperParallel::setup() {
  const size_t buffer_size = static_cast<size_t>(this->width_) * this->height_ / 2;
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  this->buffer_ = allocator.allocate(buffer_size);
  this->previous_ = allocator.allocate(buffer_size);
  if (this->buffer_ == nullptr || this->previous_ == nullptr) {
    this->mark_failed(LOG_STR("Frame buffer allocation failed"));
    return;
  }
  this->canvas_.init(this->buffer_, this->width_, this->height_);
  memset(this->buffer_, 0xFF, buffer_size);
  memset(this->previous_, 0xFF, buffer_size);
  setup_output_pin(this->oe_pin_, false);
  setup_output_pin(this->mode_pin_, false);

  this->line_words_ = this->width_ / 4;
  this->total_lines_ = (this->height_ + PREFIX_LINES + SUFFIX_LINES + BOUNCE_LINES - 1) / BOUNCE_LINES * BOUNCE_LINES;
  for (auto &frame : this->frames_) {
    frame = allocator.allocate(static_cast<size_t>(this->line_words_) * this->total_lines_);
    if (frame == nullptr) {
      this->mark_failed(LOG_STR("Frame buffer allocation failed"));
      return;
    }
  }
  // The task on core 1 shares the core with the loop task, so it runs at the loop's priority
  if (xTaskCreatePinnedToCore(render_task, "epd_render0", 3072, this, 5, &this->render_tasks_[0], 0) != pdPASS ||
      xTaskCreatePinnedToCore(render_task, "epd_render1", 3072, this, 1, &this->render_tasks_[1], 1) != pdPASS) {
    this->mark_failed(LOG_STR("Render task creation failed"));
    return;
  }

  esp_lcd_rgb_panel_config_t config{};
  config.clk_src = LCD_CLK_SRC_DEFAULT;
  config.timings.pclk_hz = this->pixel_clock_;
  config.timings.h_res = this->line_words_;
  config.timings.v_res = this->total_lines_;
  config.timings.hsync_pulse_width = LE_CLOCKS;
  config.timings.hsync_back_porch = BACK_PORCH_CLOCKS;
  config.timings.hsync_front_porch = FRONT_PORCH_CLOCKS;
  config.timings.vsync_pulse_width = 1;
  config.timings.vsync_back_porch = 0;
  config.timings.vsync_front_porch = 1;
  config.timings.flags.hsync_idle_low = 1;
  config.timings.flags.de_idle_high = 1;
  config.data_width = BUS_WIDTH;
  config.bounce_buffer_size_px = this->line_words_ * BOUNCE_LINES;
  config.dma_burst_size = 64;
  config.hsync_gpio_num = static_cast<gpio_num_t>(this->le_pin_);
  config.vsync_gpio_num = GPIO_NUM_NC;
  config.de_gpio_num = static_cast<gpio_num_t>(this->sph_pin_);
  config.pclk_gpio_num = static_cast<gpio_num_t>(this->pclk_pin_);
  config.disp_gpio_num = GPIO_NUM_NC;
  for (auto &pin : config.data_gpio_nums)
    pin = GPIO_NUM_NC;
  for (size_t i = 0; i != DATA_PIN_COUNT; i++)
    config.data_gpio_nums[i] = static_cast<gpio_num_t>(this->data_pins_[i]);
  config.data_gpio_nums[CKV_DATA_LINE] = static_cast<gpio_num_t>(this->ckv_pin_);
  config.data_gpio_nums[STV_DATA_LINE] = static_cast<gpio_num_t>(this->stv_pin_);
  config.flags.no_fb = 1;
  config.flags.refresh_on_demand = 1;

  esp_err_t err = esp_lcd_new_rgb_panel(&config, &this->panel_);
  if (err == ESP_OK) {
    esp_lcd_rgb_panel_event_callbacks_t callbacks{};
    callbacks.on_vsync = on_frame_end;
    callbacks.on_bounce_empty = fill_bounce_buffer;
    err = esp_lcd_rgb_panel_register_event_callbacks(this->panel_, &callbacks, this);
  }
  if (err == ESP_OK)
    err = esp_lcd_panel_reset(this->panel_);
  if (err == ESP_OK)
    err = esp_lcd_panel_init(this->panel_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "LCD setup failed: %s", esp_err_to_name(err));
    this->mark_failed(LOG_STR("LCD setup failed"));
    return;
  }
  esp_rom_gpio_connect_out_signal(this->stv_pin_, soc_lcd_rgb_signals[0].data_sigs[STV_DATA_LINE], true, false);
  this->updates_since_full_ = this->full_update_every_;
  this->disable_loop();
}

void EPaperParallel::dump_config() {
  LOG_DISPLAY("", "E-Paper parallel", this);
  ESP_LOGCONFIG(TAG,
                "  Pixel clock: %" PRIu32 " Hz\n"
                "  Lines per frame: %u, line length %u clocks\n"
                "  Data pins: %u %u %u %u %u %u %u %u\n"
                "  PCLK pin: %u, LE pin: %u, SPH pin: %u, CKV pin: %u, STV pin: %u\n"
                "  CKV high: %u clocks\n"
                "  Full update every: %u",
                this->pixel_clock_, this->total_lines_,
                (unsigned) (this->line_words_ + LE_CLOCKS + BACK_PORCH_CLOCKS + FRONT_PORCH_CLOCKS),
                this->data_pins_[0], this->data_pins_[1], this->data_pins_[2], this->data_pins_[3], this->data_pins_[4],
                this->data_pins_[5], this->data_pins_[6], this->data_pins_[7], this->pclk_pin_, this->le_pin_,
                this->sph_pin_, this->ckv_pin_, this->stv_pin_, this->ckv_high_clocks_, this->full_update_every_);
  LOG_PIN("  OE Pin: ", this->oe_pin_);
  LOG_PIN("  MODE Pin: ", this->mode_pin_);
}

void EPaperParallel::update_transform_() {
  this->canvas_.set_transform(Gray4Canvas::rotated(this->transform_, this->rotation_));
}

void EPaperParallel::fill(Color color) {
  if (this->get_clipping().is_set()) {
    Display::fill(color);
    return;
  }
  this->canvas_.fill(Gray4Canvas::color_to_level(color));
}

void HOT EPaperParallel::draw_pixel_at(int x, int y, Color color) {
  if (this->is_point_clipped(x, y))
    return;
  this->canvas_.draw_pixel(x, y, Gray4Canvas::color_to_level(color));
}

// RGB565 blocks, as LVGL and images send them, are written straight into the buffer; anything else, or a block
// drawn with a clipping rectangle set, goes through draw_pixel_at()
void HOT EPaperParallel::draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr,
                                              display::ColorBitness bitness, bool big_endian, int x_offset,
                                              int y_offset, int x_pad) {
  if (bitness != display::COLOR_BITNESS_565 || this->get_clipping().is_set()) {
    Display::draw_pixels_internal(x_start, y_start, w, h, ptr, bitness, big_endian, x_offset, y_offset, x_pad);
    return;
  }
  this->canvas_.draw_rgb565(x_start, y_start, w, h, ptr, big_endian, x_offset, y_offset, x_pad);
}

void EPaperParallel::update() {
  if (this->state_ != UpdateState::UPDATE_STATE_IDLE) {
    ESP_LOGV(TAG, "Update skipped, the previous one is still running");
    return;
  }
  this->do_update_();
  if (this->updates_since_full_ >= this->full_update_every_) {
    this->passes_[0] = {nullptr, this->clear_frames_, COMMAND_DARKEN, false};
    this->passes_[1] = {nullptr, this->clear_frames_, COMMAND_LIGHTEN, false};
    this->passes_[2] = {this->waveform_, this->waveform_phases_, 0, false};
    this->pass_count_ = 3;
    // The full waveform starts from white, which the clear leaves behind
    this->old_white_ = true;
    this->updates_since_full_ = 0;
  } else {
    // Changed pixels go to white, then down to their new level, as in a full update
    this->passes_[0] = {nullptr, this->clear_frames_, COMMAND_LIGHTEN, true};
    this->passes_[1] = {this->waveform_, this->waveform_phases_, 0, true};
    this->pass_count_ = 2;
    this->old_white_ = false;
  }
  this->updates_since_full_++;
  this->start_update_();
}

void EPaperParallel::start_update_() {
  // Called from update() after the drawing, so not the cached loop time, which predates the drawing
  this->update_start_ = millis();
  this->frame_count_ = 0;
  this->pmic_->request_power(true);
  this->state_ = UpdateState::UPDATE_STATE_POWERING_UP;
  this->high_freq_.start();
  this->enable_loop();
}

void EPaperParallel::loop() {
  switch (this->state_) {
    case UpdateState::UPDATE_STATE_IDLE:
      this->disable_loop();
      return;

    case UpdateState::UPDATE_STATE_POWERING_UP:
      switch (this->pmic_->get_power_state()) {
        case tps65185::PowerState::POWER_STATE_GOOD:
          break;
        case tps65185::PowerState::POWER_STATE_FAILED:
          this->status_set_warning(LOG_STR("Panel power failed"));
          this->high_freq_.stop();
          this->state_ = UpdateState::UPDATE_STATE_IDLE;
          return;
        default:
          return;
      }
      ESP_LOGV(TAG, "Panel power up took %" PRIu32 " ms", App.get_loop_component_start_time() - this->update_start_);
      this->status_clear_warning();
      if (this->oe_pin_ != nullptr)
        this->oe_pin_->digital_write(true);
      if (this->mode_pin_ != nullptr)
        this->mode_pin_->digital_write(true);
      this->pass_index_ = 0;
      this->phase_index_ = 0;
      this->load_phase_();
      this->back_ = 0;
      this->have_next_ = true;
      this->frame_running_ = false;
      this->next_ready_.store(false);
      this->start_render_();
      this->state_ = UpdateState::UPDATE_STATE_RUNNING;
      return;

    case UpdateState::UPDATE_STATE_RUNNING:
      if (this->frame_running_) {
        if (!this->frame_done_.load()) {
          if (App.get_loop_component_start_time() - this->frame_start_ > FRAME_TIMEOUT_MS) {
            this->status_set_warning(LOG_STR("Frame timed out"));
            this->finish_update_(false);
          }
          return;
        }
        this->frame_running_ = false;
        this->frame_count_++;
      }
      if (!this->have_next_) {
        this->finish_update_(true);
        return;
      }
      if (!this->next_ready_.load())
        return;
      this->next_ready_.store(false);
      this->front_ = this->back_;
      this->frame_done_.store(false);
      if (esp_lcd_rgb_panel_refresh(this->panel_) != ESP_OK) {
        this->status_set_warning(LOG_STR("Frame start failed"));
        this->finish_update_(false);
        return;
      }
      this->frame_start_ = App.get_loop_component_start_time();
      this->frame_running_ = true;
      this->have_next_ = this->advance_phase_();
      if (this->have_next_) {
        this->back_ ^= 1;
        this->load_phase_();
        this->start_render_();
      }
      return;
  }
}

bool EPaperParallel::advance_phase_() {
  if (++this->phase_index_ < this->passes_[this->pass_index_].count)
    return true;
  this->phase_index_ = 0;
  return ++this->pass_index_ < this->pass_count_;
}

void EPaperParallel::load_phase_() {
  const Pass &pass = this->passes_[this->pass_index_];
  if (pass.phases == nullptr && !pass.changed_only) {
    // 0x55 repeats the command for each of the 4 pixels in a byte
    this->constant_pixels_ = pass.command * 0x55 * 0x01010101;
    return;
  }
  this->constant_pixels_ = 0;
  const uint8_t *phase = pass.phases != nullptr ? pass.phases + PHASE_BYTES * this->phase_index_ : nullptr;
  for (size_t to = 0; to != 16; to++) {
    for (size_t from = 0; from != 16; from++) {
      uint8_t code;
      if (pass.changed_only && to == from) {
        code = 0;
      } else if (pass.phases == nullptr) {
        code = pass.command;
      } else {
        const size_t source = pass.changed_only ? 15 : from;
        code = (progmem_read_byte(&phase[to * 4 + source / 4]) >> (6 - 2 * (source % 4))) & 0x03;
      }
      for (size_t n = 0; n != 4; n++)
        this->lut_[n][(to << 4) | from] = code << (6 - 2 * n);
    }
  }
}

void EPaperParallel::finish_update_(bool shown) {
  if (this->oe_pin_ != nullptr)
    this->oe_pin_->digital_write(false);
  if (this->mode_pin_ != nullptr)
    this->mode_pin_->digital_write(false);
  this->pmic_->request_power(false);
  if (shown) {
    memcpy(this->previous_, this->buffer_, static_cast<size_t>(this->width_) * this->height_ / 2);
  } else {
    // What the panel shows is not known, so the next update starts with a clear
    this->updates_since_full_ = this->full_update_every_;
  }
  ESP_LOGV(TAG, "Update took %" PRIu32 " ms for %u frames", App.get_loop_component_start_time() - this->update_start_,
           this->frame_count_);
  this->high_freq_.stop();
  this->state_ = UpdateState::UPDATE_STATE_IDLE;
}

bool IRAM_ATTR EPaperParallel::on_frame_end(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *data,
                                            void *ctx) {
  auto *self = static_cast<EPaperParallel *>(ctx);
  self->frame_done_.store(true);
  self->enable_loop_soon_any_context();
  return false;
}

bool IRAM_ATTR EPaperParallel::fill_bounce_buffer(esp_lcd_panel_handle_t panel, void *buf, int pos_px, int len_bytes,
                                                  void *ctx) {
  auto *self = static_cast<EPaperParallel *>(ctx);
  // Each 32-bit read is 4 pixel bytes, which become 4 bus words
  const int quads = self->line_words_ / 4;
  const int ckv_start = quads - self->ckv_high_clocks_ / 4;
  const auto *src = reinterpret_cast<const uint32_t *>(self->frames_[self->front_] + pos_px);
  auto *dst = static_cast<uint32_t *>(buf);
  int line = pos_px / self->line_words_;
  for (int lines = len_bytes / 2 / self->line_words_; lines != 0; lines--, line++) {
    const uint32_t start = line == 0 ? STV_BIT | (STV_BIT << 16) : 0;
    const uint32_t ckv = start | CKV_BIT | (CKV_BIT << 16);
    for (int x = 0; x != quads; x++) {
      const uint32_t ctrl = x < ckv_start ? start : ckv;
      const uint32_t b = *src++;
      dst[0] = (b & 0xFF) | ((b & 0xFF00) << 8) | ctrl;
      dst[1] = ((b >> 16) & 0xFF) | ((b >> 8) & 0xFF0000) | ctrl;
      dst += 2;
    }
  }
  return false;
}

void EPaperParallel::start_render_() {
  // A constant frame already in the back buffer needs no work
  if (this->constant_pixels_ != 0 && this->frame_contents_[this->back_] == this->constant_pixels_) {
    this->next_ready_.store(true);
    return;
  }
  this->frame_contents_[this->back_] = this->constant_pixels_;
  this->renders_pending_.store(2);
  xTaskNotifyGive(this->render_tasks_[0]);
  xTaskNotifyGive(this->render_tasks_[1]);
}

void EPaperParallel::render_task(void *param) {
  auto *self = static_cast<EPaperParallel *>(param);
  const int half = xPortGetCoreID();
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const int lines = self->total_lines_ / 2;
    const int first = half * lines;
    self->render_lines_(self->frames_[self->back_] + first * self->line_words_, first, lines);
    if (self->renders_pending_.fetch_sub(1) == 1) {
      self->next_ready_.store(true);
      self->enable_loop_soon_any_context();
    }
  }
}

// The command byte for 4 pixels, from 16 bits of the new and old images
static inline uint32_t pixel_byte(const uint8_t (*lut)[256], uint32_t n, uint32_t o) {
  return lut[0][((n << 4) & 0xF0) | (o & 0x0F)] | lut[1][(n & 0xF0) | ((o >> 4) & 0x0F)] |
         lut[2][((n >> 4) & 0xF0) | ((o >> 8) & 0x0F)] | lut[3][((n >> 8) & 0xF0) | ((o >> 12) & 0x0F)];
}

__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
void EPaperParallel::render_lines_(uint8_t *out, int first_line, int lines) {
  const int line_words = this->line_words_;
  const size_t row_words = this->width_ / 8;
  const int height = this->height_;
  const uint8_t (*lut)[256] = this->lut_;
  const uint32_t constant = this->constant_pixels_;
  const bool old_white = this->old_white_;
  const uint32_t *cur_base = reinterpret_cast<const uint32_t *>(this->buffer_);
  const uint32_t *old_base = reinterpret_cast<const uint32_t *>(this->previous_);
  for (int i = 0; i != lines; i++, out += line_words) {
    const int row = first_line + i - PREFIX_LINES;
    if (row < 0 || row >= height) {
      memset(out, 0, line_words);
      continue;
    }
    if (constant != 0) {
      memset(out, constant & 0xFF, line_words);
      continue;
    }
    const uint32_t *cur = cur_base + row * row_words;
    auto *out16 = reinterpret_cast<uint16_t *>(out);
    if (old_white) {
      for (size_t x = 0; x != row_words; x++) {
        const uint32_t n = cur[x];
        out16[x] = pixel_byte(lut, n, 0xFFFF) | (pixel_byte(lut, n >> 16, 0xFFFF) << 8);
      }
    } else {
      const uint32_t *old = old_base + row * row_words;
      for (size_t x = 0; x != row_words; x++) {
        const uint32_t n = cur[x];
        const uint32_t o = old[x];
        out16[x] = pixel_byte(lut, n, o) | (pixel_byte(lut, n >> 16, o >> 16) << 8);
      }
    }
  }
}

}  // namespace esphome::epaper_parallel
#endif  // USE_ESP32_VARIANT_ESP32S3
