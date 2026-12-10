#ifdef USE_ESP32_VARIANT_ESP32S3
#include "epaper_parallel.h"
#include "waveforms.h"

#include <algorithm>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/gpio_pin.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <driver/gpio.h>
#include <esp_attr.h>
#include <esp_lcd_panel_ops.h>
#include <esp_rom_gpio.h>
#include <hal/lcd_periph.h>
#include <soc/gpio_sig_map.h>

namespace esphome::epaper_parallel {

ESPHOME_LOG_TAG(TAG, "epaper_parallel");

// The LCD peripheral runs a 16-bit bus: the low byte carries 4 pixels, the high byte the gate driver clocks
static constexpr size_t BUS_WIDTH = 16;
static constexpr size_t CKV_DATA_LINE = 8;
// STV, or SPH on a board with a config register. Both are active low and the output is inverted, so the idle level
// of the data lines leaves them high.
static constexpr size_t INVERTED_DATA_LINE = 9;
// The config register data, clock and strobe inputs
static constexpr size_t CONFIG_DATA_LINE = 10;
static constexpr uint16_t CKV_BIT = 1 << CKV_DATA_LINE;
static constexpr uint16_t STV_BIT = 1 << INVERTED_DATA_LINE;
static constexpr uint16_t SPH_BIT = 1 << INVERTED_DATA_LINE;
// Lines before the first row: STV with one gate clock, then one more gate clock
static constexpr uint16_t PREFIX_LINES = 2;
// Lines after the last row, with no-op data, so the gate driver clocks the last row out
static constexpr uint16_t SUFFIX_LINES = 2;
static constexpr uint16_t BOUNCE_LINES = 16;
static constexpr uint32_t LE_CLOCKS = 4;
static constexpr uint32_t BACK_PORCH_CLOCKS = 4;
static constexpr uint32_t FRONT_PORCH_CLOCKS = 12;
// A frame takes about 10 ms; one that has not finished by then never will
static constexpr uint32_t FRAME_TIMEOUT_MS = 1000;

void EPaperParallel::setup() {
  if (this->has_config_register_) {
    // The register comes up in an unknown state, which may have the panel power on
    for (auto pin : this->config_pins_) {
      gpio_set_level(static_cast<gpio_num_t>(pin), 0);
      gpio_set_direction(static_cast<gpio_num_t>(pin), GPIO_MODE_OUTPUT);
    }
    this->config_on_gpio_ = true;
    this->config_encoder_.set_bits(1 << CONFIG_DATA_LINE, 1 << (CONFIG_DATA_LINE + 1), 1 << (CONFIG_DATA_LINE + 2));
    // Panel power off, as the LilyGo driver leaves it between updates
    this->config_value_ = CONFIG_POWER_ENABLE | CONFIG_POWER_DISABLE;
    this->write_config_register_(this->config_value_);
  }
  const size_t buffer_size = this->buffer_size_();
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  this->buffer_ = allocator.allocate(buffer_size);
  this->previous_ = allocator.allocate(buffer_size);
  if (this->buffer_ == nullptr || this->previous_ == nullptr) {
    this->release_();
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
      this->release_();
      this->mark_failed(LOG_STR("Frame buffer allocation failed"));
      return;
    }
  }
  // The task on core 1 shares the core with the loop task, so it runs at the loop's priority
  if (xTaskCreatePinnedToCore(render_task, "epd_render0", 3072, this, 5, &this->render_tasks_[0], 0) != pdPASS ||
      xTaskCreatePinnedToCore(render_task, "epd_render1", 3072, this, 1, &this->render_tasks_[1], 1) != pdPASS) {
    this->release_();
    this->mark_failed(LOG_STR("Render task creation failed"));
    return;
  }

  const uint16_t line_length = this->line_words_ + this->line_prefix_words_();
  if (this->has_config_register_) {
    this->first_line_ = RAMAllocator<uint16_t>(RAMAllocator<uint16_t>::ALLOC_INTERNAL).allocate(line_length);
    if (this->first_line_ == nullptr) {
      this->release_();
      this->mark_failed(LOG_STR("Frame buffer allocation failed"));
      return;
    }
  }
  esp_lcd_rgb_panel_config_t config{};
  config.clk_src = LCD_CLK_SRC_DEFAULT;
  config.timings.pclk_hz = this->pixel_clock_;
  config.timings.h_res = line_length;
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
  config.bounce_buffer_size_px = line_length * BOUNCE_LINES;
  config.dma_burst_size = 64;
  config.vsync_gpio_num = GPIO_NUM_NC;
  config.pclk_gpio_num = static_cast<gpio_num_t>(this->pclk_pin_);
  config.disp_gpio_num = GPIO_NUM_NC;
  for (auto &pin : config.data_gpio_nums)
    pin = GPIO_NUM_NC;
  for (size_t i = 0; i != DATA_PIN_COUNT; i++)
    config.data_gpio_nums[i] = static_cast<gpio_num_t>(this->data_pins_[i]);
  config.data_gpio_nums[CKV_DATA_LINE] = static_cast<gpio_num_t>(this->ckv_pin_);
  uint8_t inverted_pin;
  if (this->has_config_register_) {
    // LE and STV come from the register, which each line starts by writing, and SPH is a data line, low for the
    // pixel words
    config.hsync_gpio_num = GPIO_NUM_NC;
    config.de_gpio_num = GPIO_NUM_NC;
    inverted_pin = this->sph_pin_;
    for (size_t i = 0; i != this->config_pins_.size(); i++)
      config.data_gpio_nums[CONFIG_DATA_LINE + i] = static_cast<gpio_num_t>(this->config_pins_[i]);
    this->pixel_bits_ = SPH_BIT | (SPH_BIT << 16);
    this->start_bits_ = 0;
  } else {
    config.hsync_gpio_num = static_cast<gpio_num_t>(this->le_pin_);
    config.de_gpio_num = static_cast<gpio_num_t>(this->sph_pin_);
    inverted_pin = this->stv_pin_;
    this->pixel_bits_ = 0;
    this->start_bits_ = STV_BIT | (STV_BIT << 16);
  }
  config.data_gpio_nums[INVERTED_DATA_LINE] = static_cast<gpio_num_t>(inverted_pin);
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
    this->release_();
    this->mark_failed(LOG_STR("LCD setup failed"));
    return;
  }
  esp_rom_gpio_connect_out_signal(inverted_pin, soc_lcd_rgb_signals[0].data_sigs[INVERTED_DATA_LINE], true, false);
  // The LCD has taken the config register inputs over, and holds them low while idle
  this->config_on_gpio_ = false;
  this->updates_since_full_ = this->full_update_every_;
  this->disable_loop();
}

void EPaperParallel::release_() {
  for (auto &task : this->render_tasks_) {
    if (task != nullptr)
      vTaskDelete(task);
    task = nullptr;
  }
  if (this->panel_ != nullptr)
    esp_lcd_panel_del(this->panel_);
  this->panel_ = nullptr;
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  const size_t buffer_size = this->buffer_size_();
  allocator.deallocate(this->buffer_, buffer_size);
  allocator.deallocate(this->previous_, buffer_size);
  this->buffer_ = this->previous_ = nullptr;
  // An empty canvas ignores drawing
  this->canvas_.init(nullptr, 0, 0);
  for (auto &frame : this->frames_) {
    allocator.deallocate(frame, static_cast<size_t>(this->line_words_) * this->total_lines_);
    frame = nullptr;
  }
  RAMAllocator<uint16_t>(RAMAllocator<uint16_t>::ALLOC_INTERNAL)
      .deallocate(this->first_line_, this->line_words_ + this->line_prefix_words_());
  this->first_line_ = nullptr;
}

bool EPaperParallel::teardown() {
  if (this->is_failed())
    return true;
  if (this->state_ == UpdateState::UPDATE_STATE_IDLE && this->renders_pending_.load() == 0 && !this->update_pending_)
    return true;
  // Teardown passes don't move the loop clock on, which loop() times its frames by
  LoopBlockingGuard clock{this, LOG_STR("teardown"), millis()};
  this->loop();
  return false;
}

void EPaperParallel::on_powerdown() {
  if (this->state_ != UpdateState::UPDATE_STATE_IDLE) {
    this->set_panel_outputs_(false);
    // A PMIC turns its rails off itself as it powers down
    if (this->has_config_register_)
      this->request_power_(false);
    this->state_ = UpdateState::UPDATE_STATE_IDLE;
  }
  // Every output low, as the LilyGo driver leaves the register for deep sleep. This also switches the battery
  // voltage divider off.
  if (this->has_config_register_) {
    this->config_value_ = 0;
    this->write_config_register_(0);
  }
}

void EPaperParallel::set_panel_outputs_(bool on) {
  if (this->has_config_register_) {
    if (on) {
      this->config_value_ |= CONFIG_OE | CONFIG_MODE;
    } else {
      this->config_value_ &= ~(CONFIG_OE | CONFIG_MODE);
    }
    this->write_config_register_(this->config_value_);
  }
  if (this->oe_pin_ != nullptr)
    this->oe_pin_->digital_write(on);
  if (this->mode_pin_ != nullptr)
    this->mode_pin_->digital_write(on);
}

void EPaperParallel::request_power_(bool on) {
#ifdef USE_EPAPER_PARALLEL_TPS65185
  if (this->pmic_ != nullptr) {
    this->pmic_->request_power(on);
    return;
  }
#endif
  if (!this->has_config_register_)
    return;
  // The order and delays the LilyGo driver uses: the boost converter, then the negative and the positive rails
  uint8_t &value = this->config_value_;
  if (on) {
    value = (value & ~CONFIG_POWER_DISABLE) | CONFIG_POWER_ENABLE;
    this->write_config_register_(value);
    delayMicroseconds(100);
    value |= CONFIG_NEG_POWER;
    this->write_config_register_(value);
    delayMicroseconds(500);
    value |= CONFIG_POS_POWER;
    this->write_config_register_(value);
    delayMicroseconds(100);
    value |= CONFIG_STV;
    this->write_config_register_(value);
  } else {
    value &= ~CONFIG_POS_POWER;
    this->write_config_register_(value);
    delayMicroseconds(10);
    value &= ~CONFIG_NEG_POWER;
    this->write_config_register_(value);
    delayMicroseconds(100);
    value |= CONFIG_POWER_DISABLE;
    this->write_config_register_(value);
    value &= ~CONFIG_STV;
    this->write_config_register_(value);
  }
}

bool EPaperParallel::power_good_() const {
#ifdef USE_EPAPER_PARALLEL_TPS65185
  if (this->pmic_ != nullptr)
    return this->pmic_->get_power_state() == tps65185::PowerState::POWER_STATE_GOOD;
#endif
  // The config register switched the rails on in request_power_()
  return true;
}

bool EPaperParallel::power_failed_() const {
#ifdef USE_EPAPER_PARALLEL_TPS65185
  if (this->pmic_ != nullptr)
    return this->pmic_->get_power_state() == tps65185::PowerState::POWER_STATE_FAILED;
#endif
  return false;
}

void EPaperParallel::write_config_register_(uint8_t value) {
  const auto data = static_cast<gpio_num_t>(this->config_pins_[0]);
  const auto clock = static_cast<gpio_num_t>(this->config_pins_[1]);
  const auto strobe = static_cast<gpio_num_t>(this->config_pins_[2]);
  if (!this->config_on_gpio_) {
    // Only called while no frame runs, so the LCD holds the inputs low
    for (auto pin : this->config_pins_) {
      gpio_set_level(static_cast<gpio_num_t>(pin), 0);
      esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
    }
    this->config_on_gpio_ = true;
  }
  // The same words the LCD sends, one at a time
  std::array<uint16_t, ConfigRegisterEncoder::WRITE_WORDS> words;
  this->config_encoder_.write(words.data(), value);
  for (uint16_t word : words) {
    gpio_set_level(data, (word >> CONFIG_DATA_LINE) & 1);
    gpio_set_level(clock, (word >> (CONFIG_DATA_LINE + 1)) & 1);
    gpio_set_level(strobe, (word >> (CONFIG_DATA_LINE + 2)) & 1);
  }
  gpio_set_level(strobe, 0);
}

void EPaperParallel::connect_config_register_() {
  // Each line latches the previous row with the register at its current value
  this->config_encoder_.latch(this->line_prefix_.data(), this->config_value_ | CONFIG_STV);
  // The first line latches with STV active, then ends STV while its CKV pulse is high. The gate driver takes no
  // start pulse when STV ends after CKV falls, so the panel gave no drive at all; the LilyGo driver ends it inside
  // the pulse too.
  uint16_t *line = this->config_encoder_.latch(this->first_line_, this->config_value_ & ~CONFIG_STV);
  const int ckv_start = this->line_words_ - this->ckv_high_clocks_;
  for (int x = 0; x != this->line_words_; x++)
    line[x] = SPH_BIT | (x >= ckv_start ? CKV_BIT : 0);
  std::array<uint16_t, ConfigRegisterEncoder::WRITE_WORDS> words;
  this->config_encoder_.write(words.data(), this->config_value_ | CONFIG_STV);
  // The strobe, which ends the write, comes halfway through the pulse
  const int strobe = ckv_start + this->ckv_high_clocks_ / 2;
  const int first = std::max(0, strobe - static_cast<int>(words.size() - ConfigRegisterEncoder::STROBE_WORDS));
  for (size_t i = 0; i != words.size() && first + i < this->line_words_; i++)
    line[first + i] |= words[i];
  if (!this->config_on_gpio_)
    return;
  // The GPIOs were left low, as the LCD drives the inputs while idle
  for (size_t i = 0; i != this->config_pins_.size(); i++) {
    esp_rom_gpio_connect_out_signal(this->config_pins_[i], soc_lcd_rgb_signals[0].data_sigs[CONFIG_DATA_LINE + i],
                                    false, false);
  }
  this->config_on_gpio_ = false;
}

void EPaperParallel::dump_config() {
  LOG_DISPLAY("", "E-Paper parallel", this);
  ESP_LOGCONFIG(
      TAG,
      "  Pixel clock: %" PRIu32 " Hz\n"
      "  Lines per frame: %u, line length %u clocks\n"
      "  Data pins: %u %u %u %u %u %u %u %u\n"
      "  PCLK pin: %u, SPH pin: %u, CKV pin: %u\n"
      "  CKV high: %u clocks\n"
      "  Full update every: %u",
      this->pixel_clock_, this->total_lines_,
      (unsigned) (this->line_words_ + this->line_prefix_words_() + LE_CLOCKS + BACK_PORCH_CLOCKS + FRONT_PORCH_CLOCKS),
      this->data_pins_[0], this->data_pins_[1], this->data_pins_[2], this->data_pins_[3], this->data_pins_[4],
      this->data_pins_[5], this->data_pins_[6], this->data_pins_[7], this->pclk_pin_, this->sph_pin_, this->ckv_pin_,
      this->ckv_high_clocks_, this->full_update_every_);
  if (this->has_config_register_) {
    ESP_LOGCONFIG(TAG, "  Config register data pin: %u, clock pin: %u, strobe pin: %u", this->config_pins_[0],
                  this->config_pins_[1], this->config_pins_[2]);
  } else {
    ESP_LOGCONFIG(TAG, "  LE pin: %u, STV pin: %u", this->le_pin_, this->stv_pin_);
  }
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
  // After a failed setup the canvas is empty, and the fast path does no bounds checks
  if (this->buffer_ == nullptr)
    return;
  if (bitness != display::COLOR_BITNESS_565 || this->get_clipping().is_set()) {
    Display::draw_pixels_internal(x_start, y_start, w, h, ptr, bitness, big_endian, x_offset, y_offset, x_pad);
    return;
  }
  // LVGL's draw rounding can extend a block past the screen edge
  if (x_start < 0) {
    x_offset -= x_start;
    w += x_start;
    x_start = 0;
  }
  if (y_start < 0) {
    y_offset -= y_start;
    h += y_start;
    y_start = 0;
  }
  if (const int over = x_start + w - this->get_width(); over > 0) {
    x_pad += over;
    w -= over;
  }
  h = clamp_at_most(h, this->get_height() - y_start);
  if (w <= 0 || h <= 0)
    return;
  this->canvas_.draw_rgb565(x_start, y_start, w, h, ptr, big_endian, x_offset, y_offset, x_pad);
}

void EPaperParallel::update() {
  // A failed component's loop never runs, so it could not turn the panel power off again
  if (this->is_failed())
    return;
  // After a frame timeout the render tasks may still be finishing a frame
  if (this->state_ != UpdateState::UPDATE_STATE_IDLE || this->renders_pending_.load() != 0) {
    ESP_LOGV(TAG, "Update queued, the previous one is still running");
    this->update_pending_ = true;
    this->enable_loop();
    return;
  }
  this->update_pending_ = false;
  this->do_update_();
  // A partial update of an unchanged frame would drive no pixels, and counting it would bring the next full one sooner
  if (this->updates_since_full_ < this->full_update_every_ &&
      memcmp(this->buffer_, this->previous_, this->buffer_size_()) == 0) {
    ESP_LOGV(TAG, "Update skipped, nothing changed");
    return;
  }
  if (this->updates_since_full_ >= this->full_update_every_) {
    this->passes_[0] = {nullptr, this->clear_frames_, COMMAND_DARKEN, false};
    this->passes_[1] = {nullptr, this->clear_frames_, COMMAND_LIGHTEN, false};
    this->passes_[2] = {ED047TC1_WHITE_TO_GL16, ED047TC1_WHITE_TO_GL16_PHASES, 0, false};
    this->pass_count_ = 3;
    // The full waveform starts from white, which the clear leaves behind
    this->old_white_ = true;
    this->updates_since_full_ = 0;
  } else {
    // Changed pixels go to white, then down to their new level, as in a full update
    this->passes_[0] = {nullptr, this->clear_frames_, COMMAND_LIGHTEN, true};
    this->passes_[1] = {ED047TC1_WHITE_TO_GL16, ED047TC1_WHITE_TO_GL16_PHASES, 0, true};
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
  this->request_power_(true);
  this->state_ = UpdateState::UPDATE_STATE_POWERING_UP;
  this->high_freq_.start();
  this->enable_loop();
}

void EPaperParallel::loop() {
  switch (this->state_) {
    case UpdateState::UPDATE_STATE_IDLE:
      if (this->update_pending_ && this->renders_pending_.load() == 0) {
        this->update();
      } else if (!this->update_pending_) {
        this->disable_loop();
      }
      return;

    case UpdateState::UPDATE_STATE_POWERING_UP:
      if (this->power_failed_()) {
        this->status_set_warning(LOG_STR("Panel power failed"));
        // update() counted this one as done, so a full update it started would be lost
        this->updates_since_full_ = this->full_update_every_;
        this->high_freq_.stop();
        this->state_ = UpdateState::UPDATE_STATE_IDLE;
        return;
      }
      if (!this->power_good_())
        return;
      ESP_LOGV(TAG, "Panel power up took %" PRIu32 " ms", App.get_loop_component_start_time() - this->update_start_);
      this->status_clear_warning();
      this->set_panel_outputs_(true);
      if (this->has_config_register_)
        this->connect_config_register_();
      this->pass_index_ = 0;
      this->phase_index_ = 0;
      this->load_phase_();
      this->back_ = 0;
      this->have_next_ = true;
      this->frame_running_ = false;
      this->next_ready_.store(0);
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
      this->next_ready_.store(0);
      this->front_ = this->back_;
      this->frame_done_.store(0);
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

void EPaperParallel::load_phase_() { this->encoder_.load(this->passes_[this->pass_index_], this->phase_index_); }

void EPaperParallel::finish_update_(bool shown) {
  this->set_panel_outputs_(false);
  this->request_power_(false);
  if (shown) {
    memcpy(this->previous_, this->buffer_, this->buffer_size_());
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
  self->frame_done_.store(1);
  self->enable_loop_soon_any_context();
  return false;
}

bool IRAM_ATTR EPaperParallel::fill_bounce_buffer(esp_lcd_panel_handle_t panel, void *buf, int pos_px, int len_bytes,
                                                  void *ctx) {
  auto *self = static_cast<EPaperParallel *>(ctx);
  // Each 32-bit read is 4 pixel bytes, which become 4 bus words
  const int quads = self->line_words_ / 4;
  const int ckv_start = quads - self->ckv_high_clocks_ / 4;
  // On a board with a config register each line starts with the words that latch the previous row
  const int prefix_pairs = self->line_prefix_words_() / 2;
  const int line_length = self->line_words_ + prefix_pairs * 2;
  int line = pos_px / line_length;
  const auto *src = reinterpret_cast<const uint32_t *>(self->frames_[self->front_] + line * self->line_words_);
  auto *dst = static_cast<uint32_t *>(buf);
  for (int lines = len_bytes / 2 / line_length; lines != 0; lines--, line++) {
    if (prefix_pairs != 0) {
      if (line == 0) {
        // Prefix rows carry no pixel data, so the first line is copied whole
        const auto *words = reinterpret_cast<const uint32_t *>(self->first_line_);
        for (int i = 0; i != line_length / 2; i++)
          *dst++ = words[i];
        src += quads;
        continue;
      }
      const auto *prefix = reinterpret_cast<const uint32_t *>(self->line_prefix_.data());
      for (int i = 0; i != prefix_pairs; i++)
        *dst++ = prefix[i];
    }
    const uint32_t start = (line == 0 ? self->start_bits_ : 0) | self->pixel_bits_;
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
  if (this->encoder_.constant() != 0 && this->frame_contents_[this->back_] == this->encoder_.constant()) {
    this->next_ready_.store(1);
    return;
  }
  this->frame_contents_[this->back_] = this->encoder_.constant();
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
      self->next_ready_.store(1);
      self->enable_loop_soon_any_context();
    }
  }
}

__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
void EPaperParallel::render_lines_(uint8_t *out, int first_line, int lines) {
  const int line_words = this->line_words_;
  const size_t row_words = this->width_ / 8;
  const uint32_t constant = this->encoder_.constant();
  const auto *cur_base = reinterpret_cast<const uint32_t *>(this->buffer_);
  const auto *old_base = this->old_white_ ? nullptr : reinterpret_cast<const uint32_t *>(this->previous_);
  for (int i = 0; i != lines; i++, out += line_words) {
    const int row = first_line + i - PREFIX_LINES;
    if (row < 0 || row >= this->height_) {
      memset(out, 0, line_words);
    } else if (constant != 0) {
      memset(out, constant & 0xFF, line_words);
    } else {
      this->encoder_.encode_row(out, cur_base + row * row_words,
                                old_base == nullptr ? nullptr : old_base + row * row_words, row_words);
    }
  }
}

}  // namespace esphome::epaper_parallel
#endif  // USE_ESP32_VARIANT_ESP32S3
