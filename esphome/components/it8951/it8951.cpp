#include "it8951.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::it8951 {

ESPHOME_LOG_TAG(TAG, "it8951");

// HW_RDY low this long means the controller is stuck, so it is reset
static constexpr uint32_t BUSY_TIMEOUT_MS = 5000;
// A busy controller is polled with the fast loop only at first; after that it is busy working
static constexpr uint32_t FAST_BUSY_POLL_MS = 50;
// Longest wait for HW_RDY inside a step, between transactions that each take microseconds
static constexpr uint32_t READY_TIMEOUT_US = 100000;
// Longest slice of a buffered transfer, so the loop runs in between
static constexpr uint32_t MAX_TRANSFER_TIME_MS = 20;
// After a reset, HW_RDY means nothing until the SPI ROM has booted
static constexpr uint32_t BOOT_DELAY_MS = 300;
// For the clocks to settle after TCON_SYS_RUN
static constexpr uint32_t SYS_RUN_SETTLE_MS = 10;
// The first DevInfo read after a reset often returns garbage
static constexpr uint32_t DEV_INFO_RETRY_MS = 100;
static constexpr uint8_t DEV_INFO_ATTEMPTS = 5;
static constexpr uint8_t RECOVERY_ATTEMPTS = 3;
// LUTAFSR polling: while a waveform runs, and while waiting to see one start (for up to START_POLLS reads)
static constexpr uint32_t WAVEFORM_POLL_MS = 20;
static constexpr uint32_t WAVEFORM_START_POLL_MS = 5;
static constexpr uint8_t WAVEFORM_START_POLLS = 20;
// LUTAFSR also reads 0 for a moment before a waveform starts, so finished means this many zero reads in a row
static constexpr uint8_t WAVEFORM_IDLE_READS = 4;
// A waveform wait longer than this means the display engine is stuck, even if the controller still answers
static constexpr uint32_t WAVEFORM_TIMEOUT_MS = 15000;
// Grey levels of the two 1bpp values for monochrome: white and black
static constexpr uint16_t BGVR_MONOCHROME = 0xFF00;

// --- Lifecycle ---------------------------------------------------------------

void IT8951Display::setup() {
  // Start at a safe SPI speed; the configured one is used once the controller answers
  this->configured_data_rate_ = this->data_rate_;
  this->data_rate_ = SPI_PROBE_FREQUENCY;
  this->spi_setup();

  // Power the panel before the reset and the handshake
  for (auto *pin : this->enable_pins_)
    setup_output_pin(pin, true);
  setup_output_pin(this->reset_pin_, true);
  this->busy_pin_->setup();

  this->update_effective_transform_();
  this->reset_dirty_region_();
  this->begin_reset_(millis());
}

void IT8951Display::on_powerdown() {
  for (auto *pin : this->enable_pins_)
    pin->digital_write(false);
}

void IT8951Display::loop() { this->run_(App.get_loop_component_start_time()); }

bool IT8951Display::teardown() {
  // Power is cut after teardown: let a queued update and the panel refresh finish first, since a refresh cut short
  // leaves a faded image
  if (this->is_failed() || (!this->initialised_ && !this->request_.pending))
    return true;
  if (this->step_ == Step::STEP_IDLE && (!this->request_.pending || (this->paused_ && !this->request_.committed))) {
    if (this->asleep_)
      return true;
    this->wait_for_(WaveformWait::WAVEFORM_WAIT_FINISHED, millis());
    this->step_ = Step::STEP_SHUTDOWN_SLEEP;
  }
  this->run_(millis());
  return this->step_ == Step::STEP_SHUTDOWN_DONE;
}

// --- State machine -----------------------------------------------------------

void IT8951Display::run_(uint32_t now) {
  // Delays belong to the steps of an update or a reset; idle, the loop can be off for longer than 2^31 ms, after which
  // an old deadline would look like a future one
  const auto remaining = static_cast<int32_t>(this->delay_until_ - now);
  if (remaining > 0 && this->step_ != Step::STEP_IDLE) {
    // Running the loop continuously only shortens a delay shorter than one loop interval
    this->high_freq_.set(static_cast<uint32_t>(remaining) <= App.get_loop_interval());
    return;
  }
  this->delay_until_ = now;

  const bool uses_spi = this->wait_ != WaveformWait::WAVEFORM_WAIT_NONE ||
                        (this->step_ != Step::STEP_IDLE && this->step_ != Step::STEP_RESET_RELEASE &&
                         this->step_ != Step::STEP_FINISH && this->step_ != Step::STEP_SHUTDOWN_DONE);
  if (uses_spi && !this->controller_ready_(now))
    return;
  if (this->wait_ != WaveformWait::WAVEFORM_WAIT_NONE && !this->poll_waveform_(now))
    return;
  if (!this->run_step_(now)) {
    ESP_LOGW(TAG, "Controller stopped responding in step %u", static_cast<unsigned>(this->step_));
    this->recover_(now);
    return;
  }
  this->high_freq_.set(this->step_ != Step::STEP_IDLE && this->step_ != Step::STEP_SHUTDOWN_DONE && !this->is_failed());
}

bool IT8951Display::controller_ready_(uint32_t now) {
  if (this->busy_pin_->digital_read()) {
    this->busy_waiting_ = false;
    return true;
  }
  if (!this->busy_waiting_) {
    this->busy_waiting_ = true;
    this->busy_since_ = now;
  }
  const uint32_t busy_for = now - this->busy_since_;
  if (busy_for > BUSY_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Busy for %" PRIu32 " ms in step %u", busy_for, static_cast<unsigned>(this->step_));
    this->recover_(now);
    return false;
  }
  this->high_freq_.set(busy_for <= FAST_BUSY_POLL_MS);
  return false;
}

void IT8951Display::wait_for_(WaveformWait wait, uint32_t now) {
  this->wait_ = wait;
  this->wait_started_at_ = now;
  this->wait_count_ = wait == WaveformWait::WAVEFORM_WAIT_STARTED ? WAVEFORM_START_POLLS : WAVEFORM_IDLE_READS;
}

bool IT8951Display::poll_waveform_(uint32_t now) {
  uint16_t status;
  if (!this->read_reg_(LUTAFSR, status)) {
    ESP_LOGW(TAG, "Controller stopped responding while waiting for the waveform");
    this->recover_(now);
    return false;
  }
  if (status != 0 && now - this->wait_started_at_ > WAVEFORM_TIMEOUT_MS) {
    // The controller still answers, but its display engine does not finish
    ESP_LOGW(TAG, "Waveform still running after %" PRIu32 " ms", now - this->wait_started_at_);
    this->recover_(now);
    return false;
  }
  switch (this->wait_) {
    case WaveformWait::WAVEFORM_WAIT_IDLE:
      if (status != 0) {
        this->delay_(now, WAVEFORM_POLL_MS);
        return false;
      }
      break;
    case WaveformWait::WAVEFORM_WAIT_STARTED:
      if (status == 0 && --this->wait_count_ != 0) {
        this->delay_(now, WAVEFORM_START_POLL_MS);
        return false;
      }
      // Running, or too short to catch: either way it is over after enough zero reads
      this->wait_for_(WaveformWait::WAVEFORM_WAIT_FINISHED, now);
      this->delay_(now, WAVEFORM_POLL_MS);
      return false;
    case WaveformWait::WAVEFORM_WAIT_FINISHED:
      if (status != 0) {
        this->wait_count_ = WAVEFORM_IDLE_READS;
        this->delay_(now, WAVEFORM_POLL_MS);
        return false;
      }
      if (--this->wait_count_ != 0) {
        this->delay_(now, WAVEFORM_POLL_MS);
        return false;
      }
      break;
    case WaveformWait::WAVEFORM_WAIT_NONE:
      break;
  }
  this->wait_ = WaveformWait::WAVEFORM_WAIT_NONE;
  return true;
}

// Runs the current step. False when the controller stopped answering partway, which resets it.
bool IT8951Display::run_step_(uint32_t now) {
  switch (this->step_) {
    case Step::STEP_IDLE:
      if (!this->on_idle())
        return false;
      // on_idle() may have reset the controller, or given up on it; disable_loop() would overwrite the failed state
      if (this->step_ == Step::STEP_IDLE && !this->is_failed() && !this->start_present_(now))
        this->disable_loop();
      return true;
    case Step::STEP_RESET_RELEASE:
      this->reset_pin_->digital_write(true);
      this->delay_(now, BOOT_DELAY_MS);
      this->step_ = Step::STEP_BOOT;
      return true;
    case Step::STEP_BOOT:
      this->delay_(now, SYS_RUN_SETTLE_MS);
      this->step_ = Step::STEP_DEV_INFO_REQUEST;
      return this->command_(TCON_SYS_RUN);
    case Step::STEP_DEV_INFO_REQUEST:
      // Packed write mode, then DevInfo, which the controller prepares while HW_RDY is low
      this->step_ = Step::STEP_DEV_INFO;
      return this->write_reg_(I80CPCR, 0x0001) && this->command_(I80_CMD_GET_DEV_INFO);
    case Step::STEP_DEV_INFO:
      return this->step_dev_info_(now);
    case Step::STEP_TEMPERATURE:
      // Panels with on-die temperature sensing off (the reTerminal E1003) otherwise run the grayscale waveforms
      // against the wrong table, and pixels do not visibly change
      this->step_ = Step::STEP_READY;
      return this->command_(I80_CMD_FORCE_TEMP) && this->write_word_(I80_CMD_FORCE_TEMP_WRITE) &&
             this->write_word_(static_cast<uint16_t>(this->force_temperature_));
    case Step::STEP_READY:
      this->step_ready_();
      return true;
    case Step::STEP_WAKE:
      // Sleep only stops the clocks: registers and image memory are kept
      this->asleep_ = false;
      this->delay_(now, SYS_RUN_SETTLE_MS);
      this->to_first_present_step_(now);
      return this->command_(TCON_SYS_RUN);
    case Step::STEP_TRANSFER:
      return this->step_transfer_(now);
    case Step::STEP_CLEAN:
      return this->step_clean_(now);
    case Step::STEP_CLEAN_RESTORE:
      // The clean waveform has finished, so the display command can follow at once
      this->step_ = Step::STEP_DISPLAY;
      return this->write_reg_(UP1SR + 2, this->clean_saved_up1sr_) && this->write_reg_(BGVR, this->clean_saved_bgvr_);
    case Step::STEP_DISPLAY:
      return this->step_display_(now);
    case Step::STEP_SLEEP:
      this->asleep_ = true;
      this->step_ = Step::STEP_FINISH;
      return this->command_(TCON_SLEEP);
    case Step::STEP_FINISH:
      ESP_LOGV(TAG, "Update took %" PRIu32 " ms (mode %u, %ux%u at %u,%u)", now - this->present_started_at_,
               static_cast<unsigned>(this->active_mode_), this->area_w_, this->area_h_, this->area_x_, this->area_y_);
      // A reset has worked only once an update runs after it: counting it as done after the handshake would reset a
      // controller that fails at the configured speed, or whose display engine sticks, forever
      this->recovery_attempts_ = 0;
      this->status_clear_warning();
      this->step_ = Step::STEP_IDLE;
      return true;
    case Step::STEP_SHUTDOWN_SLEEP:
      // Best effort: power is about to go anyway
      this->command_(TCON_SLEEP);
      this->asleep_ = true;
      this->step_ = Step::STEP_SHUTDOWN_DONE;
      return true;
    case Step::STEP_SHUTDOWN_DONE:
      this->disable_loop();
      return true;
  }
  return true;
}

bool IT8951Display::step_dev_info_(uint32_t now) {
  DevInfo info{};
  if (!this->read_words_(reinterpret_cast<uint16_t *>(&info), sizeof(info) / sizeof(uint16_t)))
    return false;
  if (info.panel_width == 0 || info.panel_width > 2048 || info.panel_height == 0 || info.panel_height > 2048) {
    if (++this->dev_info_attempts_ < DEV_INFO_ATTEMPTS) {
      ESP_LOGW(TAG, "DevInfo attempt %u returned invalid data (W=%u H=%u), retrying", this->dev_info_attempts_,
               info.panel_width, info.panel_height);
      this->delay_(now, DEV_INFO_RETRY_MS);
      this->step_ = Step::STEP_DEV_INFO_REQUEST;
      return true;
    }
    ESP_LOGE(TAG, "DevInfo invalid after %u attempts (W=%u H=%u)", this->dev_info_attempts_, info.panel_width,
             info.panel_height);
    this->mark_failed(LOG_STR("Failed to read IT8951 device info"));
    this->stop_();
    return true;
  }
  if (info.panel_width != this->width_ || info.panel_height != this->height_) {
    ESP_LOGE(TAG, "Panel dimension mismatch: configured=%ux%u, DevInfo=%ux%u. Check model/dimensions settings.",
             this->width_, this->height_, info.panel_width, info.panel_height);
    this->mark_failed(LOG_STR("IT8951 panel dimensions do not match DevInfo"));
    this->stop_();
    return true;
  }
  this->dev_info_attempts_ = 0;
  this->img_buf_addr_l_ = info.img_buf_addr_l;
  this->img_buf_addr_h_ = info.img_buf_addr_h;
  ESP_LOGI(TAG, "DevInfo: %ux%u, ImgBuf 0x%04X%04X", this->width_, this->height_, this->img_buf_addr_h_,
           this->img_buf_addr_l_);
  // The VCOM SET selector depends on the panel (see I80_CMD_VCOM_WRITE_ALT); writing the same value again is harmless
  this->step_ = this->force_temperature_set_ ? Step::STEP_TEMPERATURE : Step::STEP_READY;
  return this->command_(I80_CMD_VCOM) && this->write_word_(this->vcom_register_) && this->write_word_(this->vcom_);
}

void IT8951Display::step_ready_() {
  if (this->configured_data_rate_ != 0 && this->configured_data_rate_ != this->data_rate_) {
    this->spi_teardown();
    this->set_data_rate(this->configured_data_rate_);
    this->spi_setup();
  }
  this->initialised_ = true;
  ESP_LOGD(TAG, "Controller ready");
  this->step_ = Step::STEP_IDLE;
  this->on_initialised();
}

void IT8951Display::stop_() {
  // Only after mark_failed(), which already takes the component out of the loop: disable_loop() would overwrite the
  // failed state
  this->step_ = Step::STEP_IDLE;
  this->wait_ = WaveformWait::WAVEFORM_WAIT_NONE;
  this->high_freq_.stop();
}

void IT8951Display::begin_reset_(uint32_t now) {
  // The reset leaves the controller running once BOOT has sent SYS_RUN
  this->asleep_ = false;
  this->initialised_ = false;
  this->wait_ = WaveformWait::WAVEFORM_WAIT_NONE;
  this->busy_waiting_ = false;
  this->dev_info_attempts_ = 0;
  this->reset_pin_->digital_write(false);
  this->delay_(now, this->reset_duration_);
  this->step_ = Step::STEP_RESET_RELEASE;
  this->enable_loop();
}

void IT8951Display::recover_(uint32_t now) {
  if (++this->recovery_attempts_ > RECOVERY_ATTEMPTS) {
    this->mark_failed(LOG_STR("IT8951 not responding; check the busy pin and power"));
    this->stop_();
    return;
  }
  ESP_LOGW(TAG, "Resetting the controller (attempt %u)", this->recovery_attempts_);
  this->status_set_warning();
  if (this->configured_data_rate_ != 0 && this->data_rate_ != SPI_PROBE_FREQUENCY) {
    this->spi_teardown();
    this->set_data_rate(SPI_PROBE_FREQUENCY);
    this->spi_setup();
  }
  if (this->needs_transfer()) {
    // The framebuffer still holds the frame: send all of it once the controller is back
    this->request_present_(UPDATE_MODE_GC16, false, true, false);
  } else {
    // Image memory is lost: on_initialised() clears it and has the writer draw everything again
    this->request_ = {};
  }
  this->begin_reset_(now);
}

// --- Presenting --------------------------------------------------------------

void IT8951Display::update() {
  if (!this->is_failed())
    this->request_present_(UPDATE_MODE_NONE, true, false, false);
}

void IT8951Display::update_mode(UpdateMode mode) {
  if (!this->is_failed())
    this->request_present_(mode, true, false, false);
}

void IT8951Display::refresh_now(UpdateMode mode, bool clean) {
  if (this->is_failed())
    return;
  this->paused_ = false;
  this->request_present_(mode == UPDATE_MODE_NONE ? UPDATE_MODE_GC16 : mode, false, true, clean);
  this->request_.committed = true;
}

void IT8951Display::set_refresh_paused(bool paused, UpdateMode mode) {
  if (paused) {
    if (!this->paused_) {
      ESP_LOGD(TAG, "Refresh paused");
    }
    this->paused_ = true;
    return;
  }
  if (this->paused_) {
    ESP_LOGD(TAG, "Refresh resumed");
  }
  this->paused_ = false;
  if (!this->request_.pending)
    return;
  // Present what was requested meanwhile, even if paused again before it starts; a mode replaces the one those
  // requests carried
  this->request_.committed = true;
  if (mode != UPDATE_MODE_NONE) {
    this->request_present_(mode, false, false, false);
  } else {
    this->enable_loop();
  }
}

void IT8951Display::request_present_(UpdateMode mode, bool render, bool full, bool clean) {
  if (mode > UPDATE_MODE_NONE) {
    // A lambda can return any number, which the controller would take as a waveform table
    ESP_LOGW(TAG, "Unknown update mode %u, using the default", static_cast<unsigned>(mode));
    mode = UPDATE_MODE_NONE;
  }
  if (!this->request_.pending)
    this->request_ = {};
  this->request_.pending = true;
  // A named waveform wins over the driver's choice, and the latest named one over earlier ones
  if (mode != UPDATE_MODE_NONE)
    this->request_.mode = mode;
  if (render)
    this->request_.render = true;
  if (full)
    this->request_.full = true;
  if (clean)
    this->request_.clean = true;
  this->enable_loop();
}

bool IT8951Display::start_present_(uint32_t now) {
  if (!this->initialised_ || !this->request_.pending || (this->paused_ && !this->request_.committed))
    return false;
  const PresentRequest request = this->request_;
  this->request_ = {};
  this->present_started_at_ = now;
  if (request.render)
    this->do_update_();
  if (!this->prepare_present_(request)) {
    ESP_LOGV(TAG, "Nothing to update");
    return false;
  }
  if (this->asleep_) {
    this->step_ = Step::STEP_WAKE;
  } else {
    this->to_first_present_step_(now);
  }
  return true;
}

bool IT8951Display::prepare_present_(const PresentRequest &request) {
  // UPDATE_MODE_NONE lets the driver pick: the configured update_mode, or GC16
  const bool chosen = request.mode == UPDATE_MODE_NONE;
  UpdateMode mode = request.mode;
  if (chosen)
    mode = this->default_update_mode_ != UPDATE_MODE_NONE ? this->default_update_mode_ : UPDATE_MODE_GC16;
  bool full = request.full || request.clean;
  if (!request.clean && ++this->partial_update_count_ >= this->full_update_every_) {
    // Every full_update_every-th update is a full GC16, whatever waveform was asked for, to clear the ghosting the
    // fast ones leave. A clean pass is a full clean already, so it does not count.
    mode = UPDATE_MODE_GC16;
    full = true;
  } else if (chosen && mode == UPDATE_MODE_GC16 && !this->grayscale_) {
    // Monochrome updates in between use DU: fast, absolute and flash-free. Grayscale stays on GC16: every reduced
    // grayscale waveform (GL16, GLR16, GLD16, DU4) renders incorrectly on the supported panels, driving a white
    // background to grey.
    mode = UPDATE_MODE_DU;
  }
  if (request.clean || (full && mode == UPDATE_MODE_GC16))
    this->partial_update_count_ = 0;

  if (full) {
    this->mark_all_dirty_();
  } else if (this->x_high_ > this->x_low_) {
    // A partial refresh snaps X to the 32 pixels the source driver fetches at a time, so an area that is only
    // 16-aligned would be shifted left. 32 is a load boundary for both pixel formats too.
    this->x_low_ = static_cast<uint16_t>(this->x_low_ & ~0x1F);
    this->x_high_ = std::min<uint16_t>(static_cast<uint16_t>((this->x_high_ + 0x1F) & ~0x1F), this->width_);
  }
  if (this->x_high_ <= this->x_low_ || this->y_high_ <= this->y_low_) {
    this->reset_dirty_region_();
    return false;
  }
  this->area_x_ = this->x_low_;
  this->area_y_ = this->y_low_;
  this->area_w_ = static_cast<uint16_t>(this->x_high_ - this->x_low_);
  this->area_h_ = static_cast<uint16_t>(this->y_high_ - this->y_low_);
  this->active_mode_ = mode;
  this->active_clean_ = request.clean;
  this->reset_dirty_region_();
  ESP_LOGV(TAG, "Update: %ux%u at %u,%u, mode %u%s", this->area_w_, this->area_h_, this->area_x_, this->area_y_,
           static_cast<unsigned>(mode), request.clean ? LOG_STR_LITERAL(" after a clean pass") : LOG_STR_LITERAL(""));
  return true;
}

void IT8951Display::to_first_present_step_(uint32_t now) {
  if (this->needs_transfer()) {
    this->transfer_row_ = 0;
    this->step_ = Step::STEP_TRANSFER;
  } else {
    this->to_waveform_steps_(now);
  }
}

void IT8951Display::to_waveform_steps_(uint32_t now) {
  this->wait_for_(WaveformWait::WAVEFORM_WAIT_IDLE, now);
  this->step_ = this->active_clean_ ? Step::STEP_CLEAN : Step::STEP_DISPLAY;
}

bool IT8951Display::step_transfer_(uint32_t now) {
  // One load for the whole area: rows stream into it a slice at a time across loop passes, then one LD_IMG_END
  if (this->transfer_row_ == 0 && !this->load_begin_(this->area_x_, this->area_y_, this->area_w_, this->area_h_))
    return false;
  if (!this->data_begin_())
    return false;
  const uint32_t start = millis();
  const uint16_t bytes = this->load_row_bytes_(this->area_w_);
  do {
    this->write_array(this->transfer_row_data(this->transfer_row_), bytes);
  } while (++this->transfer_row_ < this->area_h_ && millis() - start < MAX_TRANSFER_TIME_MS);
  this->disable();
  if (this->transfer_row_ < this->area_h_)
    return true;
  this->to_waveform_steps_(now);
  return this->command_(TCON_LD_IMG_END);
}

bool IT8951Display::step_clean_(uint32_t now) {
  // In 1bpp display mode each pixel shows one of the two grey levels in BGVR. With both at the background level, a
  // full-screen GC16 drives every pixel there whatever image memory holds, and image memory is left as it is.
  const uint16_t level = this->invert_colors_ ? 0x0000 : 0xFFFF;
  if (!this->read_reg_(UP1SR + 2, this->clean_saved_up1sr_) || !this->read_reg_(BGVR, this->clean_saved_bgvr_) ||
      !this->write_reg_(UP1SR + 2, static_cast<uint16_t>(this->clean_saved_up1sr_ | UP1SR_1BPP)) ||
      !this->write_reg_(BGVR, level) || !this->display_area_(0, 0, this->width_, this->height_, UPDATE_MODE_GC16))
    return false;
  // The registers have to stay as they are until the waveform has really run
  this->wait_for_(WaveformWait::WAVEFORM_WAIT_STARTED, now);
  this->step_ = Step::STEP_CLEAN_RESTORE;
  return true;
}

bool IT8951Display::step_display_(uint32_t now) {
  if (!this->grayscale_) {
    // Monochrome presents in 1bpp mode; the mode stays on between updates
    uint16_t up1sr;
    if (!this->read_reg_(UP1SR + 2, up1sr) || !this->write_reg_(UP1SR + 2, static_cast<uint16_t>(up1sr | UP1SR_1BPP)) ||
        !this->write_reg_(BGVR, BGVR_MONOCHROME))
      return false;
  }
  if (!this->display_area_(this->area_x_, this->area_y_, this->area_w_, this->area_h_, this->active_mode_))
    return false;
  if (this->waits_for_waveform() || this->sleep_when_done_ || this->recovery_attempts_ != 0) {
    // Direct draw: LVGL draws into image memory once this is idle, so stay busy until the waveform has read it.
    // Sleep: the panel supply may be cut once the controller sleeps, so let the waveform end first.
    // After a reset: it has worked only once a waveform finishes (see STEP_FINISH).
    this->wait_for_(WaveformWait::WAVEFORM_WAIT_STARTED, now);
    this->step_ = this->sleep_when_done_ ? Step::STEP_SLEEP : Step::STEP_FINISH;
  } else {
    // The next update waits for an idle display engine before its display command, which keeps this waveform off
    // this update's time
    this->step_ = Step::STEP_FINISH;
  }
  return true;
}

// --- Controller I/O ----------------------------------------------------------
//
// SPI protocol: no D/C pin; a 16-bit preamble says whether a transaction is a command (0x6000), data to write
// (0x0000) or data to read (0x1000).

bool IT8951Display::wait_ready_() const {
  // HW_RDY, on the busy pin, is high when the controller is ready
  const uint32_t start = micros();
  while (!this->busy_pin_->digital_read()) {
    if (micros() - start > READY_TIMEOUT_US)
      return false;
    delayMicroseconds(1);
  }
  return true;
}

bool IT8951Display::transaction_(uint16_t preamble, const uint16_t *words, size_t count) {
  // The controller needs HW_RDY checked after the preamble too, before the first data word
  if (!this->wait_ready_())
    return false;
  this->enable();
  this->write_byte16(preamble);
  const bool ready = this->wait_ready_();
  if (ready) {
    for (size_t i = 0; i < count; i++)
      this->write_byte16(words[i]);
  }
  this->disable();
  return ready;
}

bool IT8951Display::write_reg_(uint16_t reg, uint16_t value) {
  const uint16_t words[2] = {reg, value};
  return this->command_(TCON_REG_WR) && this->write_words_(words, 2);
}

bool IT8951Display::read_words_(uint16_t *words, size_t count) {
  if (!this->wait_ready_())
    return false;
  this->enable();
  this->write_byte16(PACKET_TYPE_READ);
  bool ready = this->wait_ready_();
  if (ready) {
    this->write_byte16(0x0000);  // dummy word: clock cycles for the controller to drive the data
    ready = this->wait_ready_();
  }
  if (ready) {
    // A byte at a time: a two-byte transfer can lose the low byte on ESP-IDF SPI DMA
    for (size_t i = 0; i < count; i++) {
      const uint8_t hi = this->transfer_byte(0);
      const uint8_t lo = this->transfer_byte(0);
      words[i] = encode_uint16(hi, lo);
    }
  }
  this->disable();
  return ready;
}

bool IT8951Display::read_reg_(uint16_t reg, uint16_t &value) {
  return this->command_(TCON_REG_RD) && this->write_word_(reg) && this->read_words_(&value, 1);
}

bool IT8951Display::display_area_(uint16_t x, uint16_t y, uint16_t w, uint16_t h, UpdateMode mode) {
  if (this->use_legacy_dpy_area_) {
    // Some panel firmwares drop DPY_BUF_AREA and the LUT engine never starts. DPY_AREA takes the buffer address from
    // LISAR, which every load programs.
    const uint16_t args[5] = {x, y, w, h, static_cast<uint16_t>(mode)};
    return this->command_(I80_CMD_DPY_AREA) && this->write_words_(args, 5);
  }
  const uint16_t args[7] = {x, y, w, h, static_cast<uint16_t>(mode), this->img_buf_addr_l_, this->img_buf_addr_h_};
  return this->command_(I80_CMD_DPY_BUF_AREA) && this->write_words_(args, 7);
}

bool IT8951Display::load_begin_(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  uint16_t args[5];
  if (this->grayscale_) {
    args[0] = static_cast<uint16_t>((LDIMG_B_ENDIAN << 8) | (PIXEL_4BPP << 4));
    args[1] = x;
    args[3] = w;
  } else {
    // Monochrome loads with the 8bpp-packed trick: x and the width count bytes of 8 pixels, one bit per pixel
    args[0] = static_cast<uint16_t>((LDIMG_L_ENDIAN << 8) | (PIXEL_8BPP << 4));
    args[1] = static_cast<uint16_t>(x / 8);
    args[3] = static_cast<uint16_t>(w / 8);
  }
  args[2] = y;
  args[4] = h;
  return this->write_reg_(static_cast<uint16_t>(LISAR + 2), this->img_buf_addr_h_) &&
         this->write_reg_(LISAR, this->img_buf_addr_l_) && this->command_(TCON_LD_IMG_AREA) &&
         this->write_words_(args, 5);
}

bool IT8951Display::data_begin_() {
  if (!this->wait_ready_())
    return false;
  this->enable();
  this->write_byte16(PACKET_TYPE_WRITE);
  if (this->wait_ready_())
    return true;
  this->disable();
  return false;
}

// --- Coordinates -------------------------------------------------------------

void IT8951Display::update_effective_transform_() {
  switch (this->rotation_) {
    case DISPLAY_ROTATION_90_DEGREES:
      this->effective_transform_ = this->transform_ ^ (TRANSFORM_SWAP_XY | TRANSFORM_MIRROR_X);
      break;
    case DISPLAY_ROTATION_180_DEGREES:
      this->effective_transform_ = this->transform_ ^ (TRANSFORM_MIRROR_Y | TRANSFORM_MIRROR_X);
      break;
    case DISPLAY_ROTATION_270_DEGREES:
      this->effective_transform_ = this->transform_ ^ (TRANSFORM_SWAP_XY | TRANSFORM_MIRROR_Y);
      break;
    default:
      this->effective_transform_ = this->transform_;
      break;
  }
}

void IT8951Display::apply_transform_(int &x, int &y) const {
  if (this->effective_transform_ & TRANSFORM_SWAP_XY)
    std::swap(x, y);
  if (this->effective_transform_ & TRANSFORM_MIRROR_X)
    x = this->width_ - x - 1;
  if (this->effective_transform_ & TRANSFORM_MIRROR_Y)
    y = this->height_ - y - 1;
}

void IT8951Display::reset_dirty_region_() {
  this->x_low_ = this->width_;
  this->x_high_ = 0;
  this->y_low_ = this->height_;
  this->y_high_ = 0;
}

// --- Diagnostics -------------------------------------------------------------

void IT8951Display::dump_config() {
  LOG_DISPLAY("", "IT8951 E-Paper", this);
  char force_temperature[24];
  if (this->force_temperature_set_) {
    snprintf(force_temperature, sizeof(force_temperature), "%d °C", this->force_temperature_);
  } else {
    strncpy(force_temperature, "(controller default)", sizeof(force_temperature));
    force_temperature[sizeof(force_temperature) - 1] = '\0';
  }
  ESP_LOGCONFIG(TAG,
                "  Model preset: %s"
                "\n  Dimensions: %dx%d"
                "\n  Image buffer addr: 0x%04X%04X"
                "\n  VCOM: %.02fV (set selector 0x%04X)"
                "\n  Force temperature: %s"
                "\n  Display command: %s"
                "\n  Sleep when done: %s"
                "\n  Full update every: %u"
                "\n  Inverted colors: %s"
                "\n  Pixel format: %s"
                "\n  Reset duration: %" PRIu32 "ms",
                this->name_ != nullptr ? this->name_ : LOG_STR_LITERAL("(unknown)"), this->get_width_internal(),
                this->get_height_internal(), this->img_buf_addr_h_, this->img_buf_addr_l_,
                static_cast<float>(this->vcom_) / 1000.0f, this->vcom_register_, force_temperature,
                this->use_legacy_dpy_area_ ? LOG_STR_LITERAL("DPY_AREA (0x0034, legacy)")
                                           : LOG_STR_LITERAL("DPY_BUF_AREA (0x0037)"),
                YESNO(this->sleep_when_done_), this->full_update_every_, YESNO(this->invert_colors_),
                this->grayscale_ ? LOG_STR_LITERAL("4bpp grayscale") : LOG_STR_LITERAL("1bpp monochrome"),
                this->reset_duration_);
  LOG_PIN("  Reset Pin: ", this->reset_pin_);
  LOG_PIN("  Busy Pin: ", this->busy_pin_);
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_UPDATE_INTERVAL(this);
}

// --- Buffered variant ---------------------------------------------------------

void IT8951BufferedDisplay::setup() {
  // Allocated before the controller starts: writers (LVGL) can draw as soon as the component is set up
  this->row_width_ = row_bytes(this->width_, this->grayscale_);
  this->buffer_length_ = static_cast<size_t>(this->row_width_) * this->height_;
  RAMAllocator<uint8_t> allocator{};
  this->buffer_ = allocator.allocate(this->buffer_length_);
  if (!this->setup_check(this->buffer_ != nullptr, LOG_STR("Failed to allocate IT8951 framebuffer")))
    return;
  IT8951Display::setup();
  // The allocator does not zero memory: start white, so undrawn areas do not show garbage
  this->fill(Color::WHITE);
}

void IT8951BufferedDisplay::dump_config() {
  IT8951Display::dump_config();
  ESP_LOGCONFIG(TAG, "  Framebuffer: %u bytes", static_cast<unsigned>(this->buffer_length_));
}

const uint8_t *IT8951BufferedDisplay::transfer_row_data(uint16_t row) const {
  // Each row of the area is a contiguous slice of the framebuffer, already in the wire format
  const uint16_t x_bytes = this->load_row_bytes_(this->area_x_);
  return &this->buffer_[(static_cast<size_t>(this->area_y_) + row) * this->row_width_ + x_bytes];
}

void IT8951BufferedDisplay::fill(Color color) {
  if (this->buffer_ == nullptr)
    return;
  if (this->get_clipping().is_set()) {
    Display::fill(color);
    return;
  }
  std::memset(this->buffer_, fill_byte(color, this->pixel_format_()), this->buffer_length_);
  this->mark_all_dirty_();
}

bool IT8951BufferedDisplay::rotate_coordinates_(int &x, int &y) {
  if (this->is_point_clipped(x, y))
    return false;
  this->apply_transform_(x, y);
  if (x >= this->width_ || y >= this->height_ || x < 0 || y < 0)
    return false;
  this->expand_dirty_region_(x, y, x + 1, y + 1);
  return true;
}

void HOT IT8951BufferedDisplay::draw_pixel_at(int x, int y, Color color) {
  if (this->buffer_ == nullptr)
    return;
  this->feed_wdt_per_pixel_();
  if (!this->rotate_coordinates_(x, y))
    return;
  this->write_pixel_native_(static_cast<uint16_t>(x), static_cast<uint16_t>(y), color);
}

void HOT IT8951BufferedDisplay::write_pixel_native_(uint16_t x, uint16_t y, const Color &color) const {
  uint8_t *row = &this->buffer_[static_cast<size_t>(y) * this->row_width_];
  if (this->grayscale_) {
    set_nibble(row, x, gray_nibble(color_to_nibble(color), this->invert_colors_));
  } else {
    set_mono_bit(row, x, mono_black(color, x, y, this->pixel_format_()));
  }
}

void HOT IT8951BufferedDisplay::draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr,
                                                     ColorBitness bitness, bool big_endian, int x_offset, int y_offset,
                                                     int x_pad) {
  // A writer may draw after an allocation failure; ignore it rather than dereference null
  if (this->buffer_ == nullptr)
    return;
  // A clipping rectangle needs a test per pixel, which the base class does; rare for bulk blits
  if (this->get_clipping().is_set()) {
    Display::draw_pixels_internal(x_start, y_start, w, h, ptr, bitness, big_endian, x_offset, y_offset, x_pad);
    return;
  }

  const size_t line_stride = static_cast<size_t>(x_offset) + w + x_pad;  // source line length in pixels
  for (int y = 0; y < h; y++) {
    App.feed_wdt();
    size_t source_idx = (static_cast<size_t>(y_offset) + y) * line_stride + x_offset;
    for (int x = 0; x < w; x++, source_idx++) {
      uint32_t color_value;
      switch (bitness) {
        case COLOR_BITNESS_565: {
          const size_t i = source_idx * 2;
          color_value = big_endian ? encode_uint16(ptr[i], ptr[i + 1]) : encode_value_le<uint16_t>(&ptr[i]);
          break;
        }
        case COLOR_BITNESS_888: {
          const size_t i = source_idx * 3;
          color_value = encode_uint24(ptr[i + 2], ptr[i + 1], ptr[i]);
          break;
        }
        default:
          color_value = ptr[source_idx];
          break;
      }
      int nx = x_start + x;
      int ny = y_start + y;
      this->apply_transform_(nx, ny);
      if (nx < 0 || ny < 0 || nx >= this->width_ || ny >= this->height_)
        continue;
      this->write_pixel_native_(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny),
                                ColorUtil::to_color(color_value, bitness));
    }
  }

  // The image of an axis-aligned rectangle under swap and mirror is axis-aligned, so its corners bound it
  int x0 = x_start, y0 = y_start;
  int x1 = x_start + w - 1, y1 = y_start + h - 1;
  this->apply_transform_(x0, y0);
  this->apply_transform_(x1, y1);
  const int nx_lo = std::max(0, std::min(x0, x1));
  const int ny_lo = std::max(0, std::min(y0, y1));
  const int nx_hi = std::min(this->width_ - 1, std::max(x0, x1));
  const int ny_hi = std::min(this->height_ - 1, std::max(y0, y1));
  if (nx_hi >= nx_lo && ny_hi >= ny_lo)
    this->expand_dirty_region_(nx_lo, ny_lo, nx_hi + 1, ny_hi + 1);
}

// --- Direct-draw variant ------------------------------------------------------

void IT8951DirectDisplay::dump_config() {
  IT8951Display::dump_config();
  ESP_LOGCONFIG(TAG, "  Framebuffer: none (direct draw)");
}

void IT8951DirectDisplay::on_initialised() {
  // Image memory holds whatever survived power-on or the reset, and there is no framebuffer to send instead: clear it,
  // then have the writer draw everything again
  if (!this->write_fill_(Color::WHITE)) {
    ESP_LOGW(TAG, "Controller stopped responding while clearing image memory");
    this->recover_(millis());
    return;
  }
  this->request_redraw_();
}

bool IT8951DirectDisplay::begin_write_() {
  // From the start of an update until its waveform has finished, the state machine owns the bus and image memory. A
  // deferred fill would erase anything drawn before on_idle() runs it, so that waits too.
  if (this->is_failed() || !this->initialised_ || this->step_ != Step::STEP_IDLE || this->fill_pending_)
    return false;
  if (this->asleep_) {
    if (!this->command_(TCON_SYS_RUN)) {
      this->recover_(millis());
      return false;
    }
    delay(SYS_RUN_SETTLE_MS);  // sleep only stops the clocks: registers and image memory are kept
    this->asleep_ = false;
  }
  return true;
}

bool IT8951DirectDisplay::write_fill_(const Color &color) {
  std::memset(this->row_buf_, fill_byte(color, this->pixel_format_()), row_bytes(this->width_, this->grayscale_));
  if (!this->load_rows_(0, 0, this->width_, this->height_, [this](uint16_t /*row*/) { return this->row_buf_; }))
    return false;
  this->mark_all_dirty_();
  return true;
}

void IT8951DirectDisplay::fill(Color color) {
  if (this->is_failed())
    return;
  if (!this->begin_write_()) {
    // on_idle() runs it once the update or the startup is over, before anything else can draw
    this->fill_color_ = color;
    this->fill_pending_ = true;
    this->enable_loop();
    return;
  }
  this->fill_pending_ = false;
  if (!this->write_fill_(color)) {
    ESP_LOGW(TAG, "Controller stopped responding during a fill");
    this->recover_(millis());
  }
}

bool IT8951DirectDisplay::on_idle() {
  if (!this->fill_pending_)
    return true;
  this->fill_pending_ = false;
  // When begin_write_() fails here, waking the controller failed and it is being reset already
  return !this->begin_write_() || this->write_fill_(this->fill_color_);
}

void HOT IT8951DirectDisplay::draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr,
                                                   ColorBitness bitness, bool big_endian, int x_offset, int y_offset,
                                                   int x_pad) {
  FlushPlan plan;
  if (!plan_flush(x_start, y_start, w, h, x_offset, y_offset, x_pad, this->effective_transform_, this->width_,
                  this->height_, plan))
    return;
  // LVGL rounds its areas to the load alignment and display.py requires an aligned panel width, so swapping,
  // mirroring and clipping keep each block aligned
  const uint16_t align = load_alignment(this->grayscale_);
  if (plan.x % align != 0 || plan.w % align != 0) {
    if (!this->alignment_warned_) {
      this->alignment_warned_ = true;
      ESP_LOGE(TAG, "Block at x=%u, %u wide, is not %u-pixel aligned; dropping it", plan.x, plan.w, align);
    }
    return;
  }
  if (!this->begin_write_()) {
    // An update is using image memory: have the writer draw everything again once the panel is free. During startup
    // and after a reset, on_initialised() asks for that itself.
    if (this->initialised_) {
      ESP_LOGD(TAG, "Panel busy; drawing again once it is free");
      this->request_redraw_();
    }
    return;
  }

  void (*pack)(uint8_t *, const uint8_t *, bool, int32_t, int32_t, uint16_t, uint16_t, uint16_t, PixelFormat);
  switch (bitness) {
    case COLOR_BITNESS_565:
      pack = pack_row<COLOR_BITNESS_565>;
      break;
    case COLOR_BITNESS_888:
      pack = pack_row<COLOR_BITNESS_888>;
      break;
    default:
      pack = pack_row<COLOR_BITNESS_332>;
      break;
  }
  const PixelFormat format = this->pixel_format_();
  const bool loaded = this->load_rows_(plan.x, plan.y, plan.w, plan.h, [&](uint16_t row) {
    pack(this->row_buf_, ptr, big_endian, plan.origin + row * plan.row_step, plan.column_step, plan.x,
         static_cast<uint16_t>(plan.y + row), plan.w, format);
    return this->row_buf_;
  });
  if (!loaded) {
    ESP_LOGW(TAG, "Controller stopped responding while drawing");
    this->recover_(millis());
    return;
  }
  this->expand_dirty_region_(plan.x, plan.y, plan.x + plan.w, plan.y + plan.h);
}

}  // namespace esphome::it8951
