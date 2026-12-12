#include "epaper_spi.h"
#include <algorithm>
#include <cinttypes>
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#ifdef USE_DEEP_SLEEP
#include "esphome/components/deep_sleep/deep_sleep_component.h"
#endif

namespace esphome::epaper_spi {

ESPHOME_LOG_TAG(TAG, "epaper_spi");
static constexpr size_t EPAPER_MAX_CMD_LOG_BYTES = 128;

PROGMEM_STRING_TABLE(EPaperStateStrings, "IDLE", "UPDATE", "RESET", "RESET_END", "SHOULD_WAIT", "INITIALISE",
                     "TRANSFER_DATA", "POWER_ON", "REFRESH_SCREEN", "POWER_OFF", "DEEP_SLEEP", "Unknown");

void EPaperBase::setup() {
  if (!this->setup_check(this->init_buffer_(this->buffer_length_), LOG_STR("Failed to initialise buffer")))
    return;
  this->setup_pins_();
  this->spi_setup();
  if (!this->is_failed())
    this->init_previous_frame_();
  this->load_sleep_state_();
}

void EPaperBase::init_previous_frame_() {
  if (this->needs_previous_frame() && !this->sent_.is_valid())
    this->init_sent_frame_(this->sent_frame_length());
}

void EPaperBase::mono_row(size_t y, uint8_t *out) {
  const size_t row_length = this->mono_row_length_();
  const size_t data_idx = y * row_length;
  for (size_t i = 0; i != row_length; i++)
    out[i] = this->buffer_[data_idx + i];
}

bool EPaperBase::woke_from_deep_sleep_() const {
#ifdef USE_DEEP_SLEEP
  return deep_sleep::woke_from_deep_sleep();
#else
  return false;
#endif
}

// The sleep state survives the controller's deep sleep in RTC memory: the update count, and whether
// the panel was left holding its image, so the first update after the wake can be partial.
void EPaperBase::load_sleep_state_() {
  if (this->sleep_state_hash_ == 0 || !this->is_using_partial_update_())
    return;
  this->sleep_state_ = global_preferences->make_preference<SleepState>(this->sleep_state_hash_, false);
  SleepState state{};
  if (this->woke_from_deep_sleep_() && this->sleep_state_.load(&state) && state.panel_holds_image) {
    this->update_count_ = state.update_count % this->full_update_every_;
    this->panel_holds_image_ = true;
    ESP_LOGD(TAG, "Panel kept its image through deep sleep; next update is %s",
             this->update_count_ != 0 ? LOG_STR_LITERAL("partial") : LOG_STR_LITERAL("full"));
  }
  // Only a wake from deep sleep may use the state, so it is cleared once read
  this->save_sleep_state_(false);
}

void EPaperBase::save_sleep_state_(bool panel_holds_image) {
  if (this->sleep_state_hash_ == 0 || !this->is_using_partial_update_())
    return;
  const SleepState state{this->update_count_, panel_holds_image};
  this->sleep_state_.save(&state);
}

// Runs before the controller sleeps or reboots, after on_safe_shutdown(): finish an update in flight,
// then note that the panel holds its image, so the first update after a wake is partial.
bool EPaperBase::teardown() {
  if (this->sleep_state_hash_ == 0)
    return true;
  if (this->state_ != EPaperState::IDLE) {
    this->loop();
    return false;
  }
  if (this->parked_)
    return true;
  this->parked_ = true;
  if (this->panel_holds_image_ && this->image_survives_sleep())
    this->save_sleep_state_(true);
  return true;
}

// Runs after teardown() even when it ran out of time: give up on an update still in flight so the panel sleeps
void EPaperBase::on_powerdown() {
  if (!this->leave_update_to_teardown_())
    return;
  if (this->state_ == EPaperState::TRANSFER_DATA)
    this->abort_transfer();
  this->power_off();
  this->set_state_(EPaperState::IDLE);
  this->on_safe_shutdown();
}

bool EPaperBase::init_buffer_(size_t buffer_length) {
  if (!this->buffer_.init(buffer_length)) {
    return false;
  }
  this->clear();
  return true;
}

bool EPaperBase::init_sent_frame_(size_t length) {
  if (!this->is_using_partial_update_() || this->sent_init_failed_)
    return false;
  if (this->sent_.init(length))
    return true;
  this->sent_init_failed_ = true;
  ESP_LOGW(TAG, "No memory for the previous frame; partial updates will send the whole drawn area");
  return false;
}

uint32_t EPaperBase::buffer_hash_() const {
  uint32_t hash = FNV1_OFFSET_BASIS;
  size_t index = 0;
  while (index != this->buffer_.size()) {
    size_t length;
    const uint8_t *data = this->buffer_.get_span(index, length);
    for (size_t i = 0; i != length; i++)
      hash = fnv1a_hash_extend(hash, data[i]);
    index += length;
  }
  return hash;
}

void EPaperBase::set_full_bounds_() {
  this->x_low_ = 0;
  this->y_low_ = 0;
  this->x_high_ = this->width_;
  this->y_high_ = this->height_;
}

void EPaperBase::reset_bounds_() {
  this->x_low_ = this->width_;
  this->x_high_ = 0;
  this->y_low_ = this->height_;
  this->y_high_ = 0;
}

void EPaperBase::setup_pins_() const {
  for (auto *pin : this->enable_pins_) {
    setup_output_pin(pin, true);
  }
  setup_output_pin(this->dc_pin_, false);

  setup_output_pin(this->reset_pin_, true);

  if (this->busy_pin_ != nullptr) {
    this->busy_pin_->setup();  // INPUT
  }
}

float EPaperBase::get_setup_priority() const { return setup_priority::PROCESSOR; }

void EPaperBase::command(uint8_t value) {
  ESP_LOGV(TAG, "Command: 0x%02X", value);
  this->dc_pin_->digital_write(false);
  this->enable();
  this->write_byte(value);
  this->disable();
}

// write a command followed by zero or more bytes of data.
void EPaperBase::cmd_data(uint8_t command, const uint8_t *ptr, size_t length) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char hex_buf[format_hex_pretty_size(EPAPER_MAX_CMD_LOG_BYTES)];
  ESP_LOGV(TAG, "Command: 0x%02X, Length: %d, Data: %s", command, length,
           format_hex_pretty_to(hex_buf, ptr, length, '.'));
#endif

  this->dc_pin_->digital_write(false);
  this->enable();
  this->write_byte(command);
  if (length > 0) {
    this->dc_pin_->digital_write(true);
    this->write_array(ptr, length);
  }
  this->disable();
}

bool EPaperBase::is_idle_() const {
  if (this->busy_pin_ == nullptr) {
    return true;
  }
  return !this->busy_pin_->digital_read();
}

bool EPaperBase::reset() { return this->hardware_reset_(); }

bool EPaperBase::hardware_reset_() {
  if (this->reset_pin_ != nullptr) {
    if (this->state_ == EPaperState::RESET) {
      this->reset_pin_->digital_write(false);
      return false;
    }
    this->reset_pin_->digital_write(true);
  }
  return true;
}

void EPaperBase::update_effective_transform_() {
  switch (this->rotation_) {
    case DISPLAY_ROTATION_90_DEGREES:
      this->effective_transform_ = this->transform_ ^ (SWAP_XY | MIRROR_X);
      break;
    case DISPLAY_ROTATION_180_DEGREES:
      this->effective_transform_ = this->transform_ ^ (MIRROR_Y | MIRROR_X);
      break;
    case DISPLAY_ROTATION_270_DEGREES:
      this->effective_transform_ = this->transform_ ^ (SWAP_XY | MIRROR_Y);
      break;
    default:
      this->effective_transform_ = this->transform_;
      break;
  }
}

void EPaperBase::update() {
  if (this->state_ != EPaperState::IDLE) {
    ESP_LOGE(TAG, "Display already in state %s", LOG_STR_ARG(EPaperStateStrings::get_log_str(this->state_)));
    return;
  }
  this->set_state_(EPaperState::UPDATE);
  this->enable_loop();
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  this->update_start_time_ = millis();
#endif
}

void EPaperBase::wait_for_idle_(bool should_wait) {
  // The wait starts when the step's delay ends, or now for a wait in the middle of a step
  const uint32_t now = millis();
  this->waiting_for_idle_start_ = static_cast<int32_t>(this->delay_until_ - now) > 0 ? this->delay_until_ : now;
  this->waiting_for_idle_ = should_wait;
}

/**
 * Called during the loop task.
 * First defer for any pending delays, then check if we are waiting for the display to become idle.
 * If not waiting for idle, process the state machine.
 */

void EPaperBase::loop() {
  auto now = millis();
  // using modulus arithmetic to handle wrap-around
  int diff = now - this->delay_until_;
  if (diff < 0) {
    // Running the loop continuously cannot shorten a delay longer than one loop interval
    this->high_frequency_loop_.set(-diff <= static_cast<int>(App.get_loop_interval()));
    return;
  }
  if (this->waiting_for_idle_) {
    if (this->is_idle_()) {
      this->waiting_for_idle_ = false;
      this->high_frequency_loop_.start();
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
      ESP_LOGV(TAG, "Screen was busy for %u ms", (unsigned) (millis() - this->waiting_for_idle_start_));
#endif
    } else {
      const uint32_t busy_for = now - this->waiting_for_idle_start_;
      if (busy_for > this->busy_timeout_seconds_ * 1000u) {
        this->abandon_update_();
        return;
      }
      if (busy_for > FAST_BUSY_POLL_MS)
        this->high_frequency_loop_.stop();
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
      if (this->waiting_for_idle_log_.allow(now)) {
        ESP_LOGV(TAG, "Waiting for idle in state %s", LOG_STR_ARG(EPaperStateStrings::get_log_str(this->state_)));
      }
#endif
      return;
    }
  }
  this->process_state_();
  if (this->is_failed())
    this->high_frequency_loop_.stop();
}

// The busy pin never cleared: give up on this update so later ones are not refused, and make the next one full
void EPaperBase::abandon_update_() {
  ESP_LOGE(TAG, "Display stayed busy for %u s in state %s; check the busy pin", (unsigned) this->busy_timeout_seconds_,
           LOG_STR_ARG(EPaperStateStrings::get_log_str(this->state_)));
  this->status_set_warning(LOG_STR("Busy pin timeout"));
  if (this->state_ == EPaperState::TRANSFER_DATA)
    this->abort_transfer();
  // Leave the panel powered down rather than with its high-voltage drivers enabled
  this->power_off();
  this->full_update_requested_ = true;
  // The request above does not survive a deep sleep, so the panel must not be trusted after one either
  this->panel_holds_image_ = false;
  this->current_data_index_ = 0;
  this->set_state_(EPaperState::IDLE);
}

/**
 * Process the state machine.
 * Typical state sequence:
 * IDLE -> RESET -> RESET_END -> UPDATE -> INITIALISE -> TRANSFER_DATA -> POWER_ON -> REFRESH_SCREEN -> POWER_OFF ->
 * DEEP_SLEEP -> IDLE
 *
 * Should a subclassed class need to override this, the method will need to be made virtual.
 */
void EPaperBase::process_state_() {
  ESP_LOGV(TAG, "Process state entered in state %s", LOG_STR_ARG(EPaperStateStrings::get_log_str(this->state_)));
  switch (this->state_) {
    default:
      ESP_LOGE(TAG, "Display is in unhandled state %s", LOG_STR_ARG(EPaperStateStrings::get_log_str(this->state_)));
      this->set_state_(EPaperState::IDLE);
      break;
    case EPaperState::IDLE:
      this->disable_loop();
      break;
    case EPaperState::RESET:
    case EPaperState::RESET_END:
      if (this->reset()) {
        this->set_state_(EPaperState::INITIALISE);
      } else {
        this->set_state_(EPaperState::RESET_END, this->reset_duration_);
      }
      break;
    case EPaperState::UPDATE:
      this->do_update_();  // Calls ESPHome (current page) lambda
      if (this->full_update_requested_) {
        // Refresh the whole panel even if nothing was drawn
        this->full_update_requested_ = false;
        this->update_count_ = 0;
        this->set_full_bounds_();
      }
      if (this->x_high_ < this->x_low_ || this->y_high_ < this->y_low_) {
        this->set_state_(EPaperState::IDLE);
        return;
      }
      if (this->is_using_partial_update_()) {
        const uint32_t frame_hash = this->buffer_hash_();
        if (this->update_count_ != 0 && this->shown_hash_valid_ && frame_hash == this->shown_hash_) {
          ESP_LOGD(TAG, "Frame unchanged, refresh skipped");
          this->reset_bounds_();
          this->set_state_(EPaperState::IDLE);
          return;
        }
        this->shown_hash_ = frame_hash;
      }
      this->drawn_since_hash_ = false;
      // Valid again only once this frame is on the panel, so an abandoned update leaves nothing to match
      this->shown_hash_valid_ = false;
      // A full update resets update_count_ to zero, so a non-zero count marks a partial one
      this->partial_ = this->update_count_ != 0;
      this->sent_count_ = 0;
      this->set_state_(EPaperState::RESET);
      break;
    case EPaperState::INITIALISE:
      if (!this->initialise(this->partial_)) {
        return;  // Not done yet, come back next loop
      }
      this->set_state_(EPaperState::TRANSFER_DATA);
      break;
    case EPaperState::TRANSFER_DATA:
      if (!this->transfer_data()) {
        return;  // Not done yet, come back next loop
      }
      if (this->sent_.is_valid() && this->sent_count_ == this->sent_.size())
        this->sent_valid_ = true;
      // A draw during the chunked push may not have reached the panel, so the next update sends the whole frame
      this->sent_hash_intact_ = this->is_using_partial_update_() && !this->drawn_since_hash_;
      if (this->drawn_since_hash_) {
        this->set_full_bounds_();
      } else {
        this->reset_bounds_();
      }
      this->set_state_(EPaperState::POWER_ON);
      break;
    case EPaperState::POWER_ON:
      this->power_on();
      this->set_state_(EPaperState::REFRESH_SCREEN);
      break;
    case EPaperState::REFRESH_SCREEN:
      this->refresh_screen(this->partial_);
      this->update_count_ = (this->update_count_ + 1) % this->full_update_every_;
      this->set_state_(EPaperState::POWER_OFF);
      break;
    case EPaperState::POWER_OFF:
      if (!this->after_refresh()) {
        return;  // Not done yet, come back next loop
      }
      this->power_off();
      this->set_state_(EPaperState::DEEP_SLEEP);
      break;
    case EPaperState::DEEP_SLEEP:
      this->deep_sleep();
      this->shown_hash_valid_ = this->sent_hash_intact_;
      this->panel_holds_image_ = this->is_using_partial_update_();
      this->status_clear_warning();
      this->set_state_(EPaperState::IDLE);
      ESP_LOGD(TAG, "Display update took %" PRIu32 " ms", millis() - this->update_start_time_);
      break;
  }
}

void EPaperBase::set_state_(EPaperState state, uint16_t delay) {
  ESP_LOGV(TAG, "Exit state %s", LOG_STR_ARG(EPaperStateStrings::get_log_str(this->state_)));
  this->state_ = state;
  // allow subclasses to nominate delays
  if (delay == 0)
    delay = this->next_delay_;
  this->next_delay_ = 0;
  this->delay_until_ = millis() + delay;
  this->wait_for_idle_(state > EPaperState::SHOULD_WAIT);
  ESP_LOGV(TAG, "Enter state %s, delay %u, wait_for_idle=%s",
           LOG_STR_ARG(EPaperStateStrings::get_log_str(this->state_)), delay, TRUEFALSE(this->waiting_for_idle_));
  // Each step of an update otherwise waits for the next loop iteration; loop() slows down again for long waits
  this->high_frequency_loop_.set(state != EPaperState::IDLE);
  if (state == EPaperState::IDLE)
    this->disable_loop();
}

void EPaperBase::start_data_() {
  this->dc_pin_->digital_write(true);
  this->enable();
}

// When the image is kept through the sleep, teardown() finishes an update in flight, which ends in deep sleep
bool EPaperBase::leave_update_to_teardown_() const {
  return this->sleep_state_hash_ != 0 && this->state_ != EPaperState::IDLE;
}

void EPaperBase::on_safe_shutdown() {
  if (!this->leave_update_to_teardown_())
    this->deep_sleep();
}

void EPaperBase::send_init_sequence_(const uint8_t *sequence, size_t length) {
  size_t index = 0;

  while (index != length) {
    if (length - index < 2) {
      this->mark_failed(LOG_STR("Malformed init sequence"));
      return;
    }
    const uint8_t cmd = sequence[index++];
    if (const uint8_t x = sequence[index++]; x == DELAY_FLAG) {
      ESP_LOGV(TAG, "Delay %dms", cmd);
      delay(cmd);
    } else {
      const uint8_t num_args = x & 0x7F;
      if (length - index < num_args) {
        ESP_LOGE(TAG, "Malformed init sequence, cmd = %X, num_args = %u", cmd, num_args);
        this->mark_failed();
        return;
      }
      this->cmd_data(cmd, sequence + index, num_args);
      index += num_args;
    }
  }
}

bool EPaperBase::initialise(bool partial) {
  this->send_init_sequence_(this->init_sequence_, this->init_sequence_length_);
  return true;
}

/**
 * Check and rotate coordinates based on the transform flags.
 * @param x
 * @param y
 * @return false if the coordinates are out of bounds
 */
bool EPaperBase::rotate_coordinates_(int &x, int &y) {
  if (this->is_point_clipped(x, y))
    return false;
  if (this->effective_transform_ & SWAP_XY)
    std::swap(x, y);
  if (this->effective_transform_ & MIRROR_X)
    x = this->width_ - x - 1;
  if (this->effective_transform_ & MIRROR_Y)
    y = this->height_ - y - 1;
  if (x >= this->width_ || y >= this->height_ || x < 0 || y < 0)
    return false;
  this->x_low_ = clamp_at_most(this->x_low_, x);
  this->x_high_ = clamp_at_least(this->x_high_, x + 1);
  this->y_low_ = clamp_at_most(this->y_low_, y);
  this->y_high_ = clamp_at_least(this->y_high_, y + 1);
  this->drawn_since_hash_ = true;
  return true;
}

/**
 *  Default implementation for monochrome displays where 8 pixels are packed to a byte.
 * @param x
 * @param y
 * @param color
 */
void HOT EPaperBase::draw_pixel_at(int x, int y, Color color) {
  if (!rotate_coordinates_(x, y))
    return;
  const size_t byte_position = y * this->row_width_ + x / 8;
  const uint8_t bit_position = x % 8;
  const uint8_t pixel_bit = 0x80u >> bit_position;
  const auto original = this->buffer_[byte_position];
  this->buffer_[byte_position] = color_to_mono(color) == 0 ? original & ~pixel_bit : original | pixel_bit;
}

namespace {
// One source row of an RGB565 block, written into a contiguous 1 bit per pixel buffer. Without SwapAxes the row lies
// along a buffer row and the bit moves by step; with it the row lies along a bit column and the byte moves by step
// rows.
template<bool SwapAxes, bool BigEndianSource>
void HOT write_rgb565_row(uint8_t *byte, uint8_t mask, int step, size_t row_width, const uint8_t *source, int count,
                          const Rgb565ToMono &to_mono) {
  const ptrdiff_t byte_step = SwapAxes ? step * static_cast<ptrdiff_t>(row_width) : 0;
  for (; count != 0; count--, source += 2) {
    const uint16_t value = BigEndianSource ? encode_uint16(source[0], source[1]) : encode_value_le<uint16_t>(source);
    if (to_mono(value)) {
      *byte |= mask;
    } else {
      *byte &= ~mask;
    }
    if constexpr (SwapAxes) {
      byte += byte_step;
    } else if (step > 0) {
      mask >>= 1;
      if (mask == 0) {
        mask = 0x80;
        byte++;
      }
    } else {
      mask <<= 1;
      if (mask == 0) {
        mask = 0x01;
        byte--;
      }
    }
  }
}
}  // namespace

// Each source column maps to one buffer coordinate and each source row to the other, each moving by 1 per pixel, so
// the visible part of a block and its dirty area are worked out once for the whole block.
void HOT EPaperBase::draw_rgb565_block_(uint8_t *buffer, int x_start, int y_start, int w, int h, const uint8_t *ptr,
                                        bool big_endian, int x_offset, int y_offset, int x_pad) {
  const bool swap = this->effective_transform_ & SWAP_XY;
  const bool mirror_x = this->effective_transform_ & MIRROR_X;
  const bool mirror_y = this->effective_transform_ & MIRROR_Y;
  // The buffer axis a source column moves along, and the one a source row moves along
  const int column_limit = swap ? this->height_ : this->width_;
  const int row_limit = swap ? this->width_ : this->height_;
  const bool column_mirrored = swap ? mirror_y : mirror_x;
  const bool row_mirrored = swap ? mirror_x : mirror_y;
  const int first_column = std::max(0, -x_start);
  const int end_column = std::min(w, column_limit - x_start);
  const int first_row = std::max(0, -y_start);
  const int end_row = std::min(h, row_limit - y_start);
  if (first_column >= end_column || first_row >= end_row)
    return;
  auto column_to_buffer = [&](int column) {
    const int u = x_start + column;
    return column_mirrored ? column_limit - 1 - u : u;
  };
  auto row_to_buffer = [&](int row) {
    const int v = y_start + row;
    return row_mirrored ? row_limit - 1 - v : v;
  };

  const int column_low = std::min(column_to_buffer(first_column), column_to_buffer(end_column - 1));
  const int row_low = std::min(row_to_buffer(first_row), row_to_buffer(end_row - 1));
  const int columns = end_column - first_column;
  const int rows = end_row - first_row;
  const int x_low = swap ? row_low : column_low;
  const int y_low = swap ? column_low : row_low;
  const int x_high = x_low + (swap ? rows : columns);
  const int y_high = y_low + (swap ? columns : rows);

  const Rgb565ToMono to_mono;
  const size_t line_stride = x_offset + w + x_pad;
  const size_t row_width = this->row_width_;
  const int step = column_mirrored ? -1 : 1;
  for (int row = first_row; row != end_row; row++) {
    const uint8_t *source = ptr + ((y_offset + row) * line_stride + x_offset + first_column) * 2;
    const int along = column_to_buffer(first_column);
    const int across = row_to_buffer(row);
    const int x = swap ? across : along;
    const int y = swap ? along : across;
    uint8_t *byte = buffer + y * row_width + x / 8;
    const uint8_t mask = 0x80u >> (x % 8);
    if (swap) {
      if (big_endian) {
        write_rgb565_row<true, true>(byte, mask, step, row_width, source, columns, to_mono);
      } else {
        write_rgb565_row<true, false>(byte, mask, step, row_width, source, columns, to_mono);
      }
    } else if (big_endian) {
      write_rgb565_row<false, true>(byte, mask, step, row_width, source, columns, to_mono);
    } else {
      write_rgb565_row<false, false>(byte, mask, step, row_width, source, columns, to_mono);
    }
  }
  this->x_low_ = clamp_at_most(this->x_low_, x_low);
  this->x_high_ = clamp_at_least(this->x_high_, x_high);
  this->y_low_ = clamp_at_most(this->y_low_, y_low);
  this->y_high_ = clamp_at_least(this->y_high_, y_high);
  this->drawn_since_hash_ = true;
}

// Writes an RGB565 block of pixels, as LVGL sends them, straight into a 1 bit per pixel buffer that is one block (the
// usual case): the same result as draw_pixel_at() for each pixel. Anything else goes through draw_pixel_at().
void HOT EPaperBase::draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr,
                                          ColorBitness bitness, bool big_endian, int x_offset, int y_offset,
                                          int x_pad) {
  size_t contiguous_length;
  uint8_t *contiguous = this->buffer_.get_span(0, contiguous_length);
  if (!this->buffer_is_mono_() || this->get_clipping().is_set() || bitness != COLOR_BITNESS_565 ||
      contiguous_length != this->buffer_length_) {
    Display::draw_pixels_internal(x_start, y_start, w, h, ptr, bitness, big_endian, x_offset, y_offset, x_pad);
    return;
  }
  this->draw_rgb565_block_(contiguous, x_start, y_start, w, h, ptr, big_endian, x_offset, y_offset, x_pad);
}

void EPaperBase::dump_config() {
  LOG_DISPLAY("", "E-Paper SPI", this);
  ESP_LOGCONFIG(TAG,
                "  Model: %s\n"
                "  SPI Data Rate: %uMHz\n"
                "  Full update every: %d\n"
                "  Partial update after deep sleep: %s\n"
                "  Swap X/Y: %s\n"
                "  Mirror X: %s\n"
                "  Mirror Y: %s",
                this->name_, (unsigned) (this->data_rate_ / 1000000), this->full_update_every_,
                this->sleep_state_hash_ == 0 ? LOG_STR_LITERAL("no") : LOG_STR_LITERAL("panel"),
                YESNO(this->transform_ & SWAP_XY), YESNO(this->transform_ & MIRROR_X),
                YESNO(this->transform_ & MIRROR_Y));
  LOG_PIN("  Reset Pin: ", this->reset_pin_);
  LOG_PIN("  DC Pin: ", this->dc_pin_);
  LOG_PIN("  Busy Pin: ", this->busy_pin_);
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_UPDATE_INTERVAL(this);
}

}  // namespace esphome::epaper_spi
