#include "lvgl_ortho.h"

#ifdef USE_LVGL_ORTHO

#include "esphome/core/log.h"

#include <cstring>

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "lv_draw_ortho.h"
#include "lv_draw_ortho_ppa.h"

namespace esphome::lvgl_ortho {

ESPHOME_LOG_TAG(TAG, "lvgl_ortho");

static constexpr size_t LINE = 128;
static constexpr size_t SCRATCH_BYTES = 64 * 1024;
LvglOrtho *LvglOrtho::instance_ = nullptr;

// ESPHome's clockwise display rotation maps to the inverse LVGL native-area
// rotation (lv_display_rotate_area), matching the stock LVGL flush path.
static lv_display_rotation_t lv_rotation(int degrees) {
  switch (degrees) {
    case 90:
      return LV_DISPLAY_ROTATION_270;
    case 180:
      return LV_DISPLAY_ROTATION_180;
    case 270:
      return LV_DISPLAY_ROTATION_90;
    default:
      return LV_DISPLAY_ROTATION_0;
  }
}

void LvglOrtho::fail_setup_(const LogString *message) {
  heap_caps_free(this->buf_);
  this->buf_ = nullptr;
  this->mark_failed(message);
  this->parent_->finish_ortho_setup(false);
}

void LvglOrtho::setup() {
  // The stock LVGL setup owns the original buffer and callbacks until all
  // allocations and matrix support have been verified.
  if (instance_ != nullptr) {
    this->fail_setup_(LOG_STR("Only one lvgl_ortho instance is supported"));
    return;
  }
  if (this->parent_->is_failed() || this->display_->is_failed()) {
    this->fail_setup_(LOG_STR("LVGL or display unavailable"));
    return;
  }
  this->disp_ = this->parent_->get_disp();
  this->width_ = this->display_->get_native_width();
  this->height_ = this->display_->get_native_height();
  if (this->disp_ == nullptr || this->width_ <= 0 || this->height_ <= 0 ||
      lv_display_get_horizontal_resolution(this->disp_) != this->width_ ||
      lv_display_get_vertical_resolution(this->disp_) != this->height_ ||
      lv_display_get_color_format(this->disp_) != LV_COLOR_FORMAT_RGB565) {
    this->fail_setup_(LOG_STR("Expected unrotated RGB565 display"));
    return;
  }
  this->stride_ = static_cast<uint32_t>(this->width_) * 2;
  const size_t size = (static_cast<size_t>(this->stride_) * this->height_ + LINE - 1) & ~(LINE - 1);
#ifdef USE_LVGL_ORTHO_NATIVE_DSI
  if (this->native_dsi_ != nullptr) {
    if (!this->prepare_native_()) {
      this->fail_setup_(LOG_STR("Native DSI requires three compatible panel buffers"));
      return;
    }
  } else
#endif
  {
    this->buf_ = static_cast<uint8_t *>(heap_caps_aligned_alloc(LINE, size, MALLOC_CAP_SPIRAM));
    if (this->buf_ == nullptr) {
      this->fail_setup_(LOG_STR("No PSRAM for Ortho framebuffer"));
      return;
    }
  }
  if (this->buf_ != nullptr && lv_draw_buf_init(&this->first_, this->width_, this->height_, LV_COLOR_FORMAT_RGB565,
                                                this->stride_, this->buf_, size) != LV_RESULT_OK) {
    this->fail_setup_(LOG_STR("Ortho framebuffer descriptor invalid"));
    return;
  }
  // Bound the optional renderer to one allocation block and two pipeline tiles.
  // The actual allocation and tile size depend on hardware availability.
  if (!lv_draw_ortho_configure(1, 2, 32768, 4096) || !lv_draw_ortho_init()) {
    this->fail_setup_(LOG_STR("Ortho allocation failed; keeping stock LVGL"));
    return;
  }
  // Matrix rotation requires DIRECT or FULL even when argument checking is enabled.
  // No refresh is executed here; keep the original buffer until takeover succeeds.
  const auto old_mode = lv_display_get_render_mode(this->disp_);
  auto *stock_buf = lv_display_get_buf_active(this->disp_);
  if (stock_buf == nullptr || stock_buf->data == nullptr) {
    this->fail_setup_(LOG_STR("Stock LVGL framebuffer unavailable"));
    return;
  }
  auto *stock_data = stock_buf->data;
  const auto stock_size = stock_buf->data_size;
  lv_display_set_render_mode(this->disp_, LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_matrix_rotation(this->disp_, true);
  if (!lv_display_get_matrix_rotation(this->disp_)) {
    lv_display_set_render_mode(this->disp_, old_mode);
    this->fail_setup_(LOG_STR("Matrix rotation unavailable; keeping stock LVGL"));
    return;
  }
  if (this->ppa_) {
    this->ppa_on_ = lv_draw_ortho_ppa_init() == ESP_OK;
    if (!this->ppa_on_) {
      ESP_LOGW(TAG, "PPA unavailable, using CPU");
    }
  }
  if (this->cores_ == 2) {
    this->cores_on_ = lv_draw_ortho_set_cores(2);
    if (!this->cores_on_) {
      ESP_LOGW(TAG, "Second core unavailable, using one core");
    }
  }
#ifdef USE_LVGL_ORTHO_NATIVE_DSI
  if (this->native_dsi_ != nullptr) {
    // FB0 is initially scanned out. LVGL rotates strictly 1 -> 2 -> 0.
    // The DSI driver fences the previous submission before each swap.
    lv_display_set_draw_buffers(this->disp_, &this->first_, &this->second_);
    if (lv_display_get_buf_active(this->disp_) != &this->first_) {
      lv_display_set_matrix_rotation(this->disp_, false);
      lv_display_set_buffers(this->disp_, stock_data, nullptr, stock_size, old_mode);
      this->fail_setup_(LOG_STR("Native framebuffer binding failed; keeping stock LVGL"));
      return;
    }
    lv_display_set_3rd_draw_buffer(this->disp_, &this->third_);
    // Mandatory: default LVGL triple-buffer synchronization may write to
    // the other off-screen buffer while the deferred DMA fence is pending.
    // The pinned renderer installs exactly two event hooks on its first takeover.
    // Its return value alone does not detect event allocation failure.
    const auto event_count = lv_display_get_event_count(this->disp_);
    if (!lv_draw_ortho_take_sync(this->disp_) || lv_display_get_event_count(this->disp_) != event_count + 2) {
      // No frame has been rendered or submitted. Rebind the untouched stock
      // allocation before releasing synchronization, so release cannot repair
      // or write to the native panel buffers.
      lv_display_set_3rd_draw_buffer(this->disp_, nullptr);
      lv_display_set_matrix_rotation(this->disp_, false);
      lv_display_set_buffers(this->disp_, stock_data, nullptr, stock_size, old_mode);
      lv_draw_ortho_release_sync(this->disp_);
      this->fail_setup_(LOG_STR("Cannot take native buffer synchronization; keeping stock LVGL"));
      return;
    }
    this->report_at_ = millis();
    this->last_sync_bytes_ = lv_draw_ortho_get_stats()->sync_bytes_copied;
    this->set_interval(10000, [this]() { this->report_native_(); });
    ESP_LOGI(TAG, "Native DSI framebuffer API, three buffers, deferred fence");
  } else
#endif
  {
    memset(this->buf_, 0, size);
    lv_display_set_draw_buffers(this->disp_, &this->first_, nullptr);
    if (lv_display_get_buf_active(this->disp_) != &this->first_) {
      lv_display_set_matrix_rotation(this->disp_, false);
      lv_display_set_buffers(this->disp_, stock_data, nullptr, stock_size, old_mode);
      this->fail_setup_(LOG_STR("Ortho framebuffer binding failed; keeping stock LVGL"));
      return;
    }
    // Allocate bounded packing storage once, never during a flush.
    this->scratch_ = static_cast<uint8_t *>(heap_caps_aligned_alloc(LINE, SCRATCH_BYTES, MALLOC_CAP_SPIRAM));
    if (this->scratch_ == nullptr) {
      ESP_LOGW(TAG, "No PSRAM for the %u KiB packing buffer; narrow areas will be copied as whole rows",
               (unsigned) (SCRATCH_BYTES / 1024));
    }
  }
  instance_ = this;
  lv_display_set_flush_cb(this->disp_, flush_cb);
  lv_display_set_rotation(this->disp_, lv_rotation(this->degrees_));
  this->parent_->finish_ortho_setup(true);
  lv_obj_invalidate(lv_display_get_screen_active(this->disp_));
}

void LvglOrtho::dump_config() {
  ESP_LOGCONFIG(TAG, "LVGL Ortho:");
  ESP_LOGCONFIG(TAG, "  Rotation: %d degrees", this->degrees_);
  ESP_LOGCONFIG(TAG, "  PPA: %s", YESNO(this->ppa_on_));
  ESP_LOGCONFIG(TAG, "  Cores: %d", this->cores_on_ ? 2 : 1);
  ESP_LOGCONFIG(TAG, "  LVGL OS: %d, shadow cache: %u, compact jobs: %d, compact gradient: %d", (int) LV_USE_OS,
                (unsigned) LV_DRAW_SW_SHADOW_CACHE_SIZE, LV_DRAW_ORTHO_COMPACT_JOBS, LV_DRAW_ORTHO_COMPACT_GRADIENT);
#ifdef USE_LVGL_ORTHO_NATIVE_DSI
  ESP_LOGCONFIG(TAG, "  Native DSI: %s", YESNO(this->native_dsi_ != nullptr && !this->is_failed()));
#endif
  if (!this->is_failed()) {
    const auto *stats = lv_draw_ortho_get_stats();
    ESP_LOGCONFIG(TAG, "  Tile pool: %u bytes (%u blocks), tile: %u bytes", (unsigned) stats->tile_pool_bytes,
                  (unsigned) stats->tile_pool_blocks, (unsigned) stats->tile_bytes);
  }
}

#ifdef USE_LVGL_ORTHO_NATIVE_DSI
bool LvglOrtho::prepare_native_() {
  auto *panel = this->native_dsi_;
  if (panel->is_failed() || !panel->supports_native_presentation(true) || panel->get_num_framebuffers() != 3 ||
      panel->get_framebuffer_color_depth() != display::COLOR_BITNESS_565 || panel->is_framebuffer_big_endian())
    return false;
  for (uint8_t i = 0; i < 3; i++) {
    void *fb = panel->get_framebuffer(i);
    if (fb == nullptr || fb != lv_draw_buf_align(fb, LV_COLOR_FORMAT_RGB565))
      return false;
    for (uint8_t j = 0; j < i; j++) {
      if (fb == this->panel_fbs_[j])
        return false;
    }
    this->panel_fbs_[i] = fb;
  }
  const size_t size = static_cast<size_t>(this->stride_) * this->height_;
  // Validate all descriptors before replacing LVGL's stock buffers.
  return lv_draw_buf_init(&this->first_, this->width_, this->height_, LV_COLOR_FORMAT_RGB565, this->stride_,
                          this->panel_fbs_[1], size) == LV_RESULT_OK &&
         lv_draw_buf_init(&this->second_, this->width_, this->height_, LV_COLOR_FORMAT_RGB565, this->stride_,
                          this->panel_fbs_[2], size) == LV_RESULT_OK &&
         lv_draw_buf_init(&this->third_, this->width_, this->height_, LV_COLOR_FORMAT_RGB565, this->stride_,
                          this->panel_fbs_[0], size) == LV_RESULT_OK;
}

void LvglOrtho::stop_native_(const LogString *message) {
  // Called only at the final DIRECT flush, after LVGL has drained draw tasks.
  // LVGL swaps buffers after the callback even without flush_ready(), so the
  // active buffer may be any of the three descriptors.
  // lv_display_set_draw_buffers() rejects a null first buffer, so the panel
  // buffers cannot be detached that way. Empty the descriptors instead:
  // lv_display_refr_timer(), which lv_refr_now() also goes through, returns
  // before rendering or waiting on the flush when the active buffer has no data.
  // Do not release synchronization, free memory or return ownership to the driver:
  // a failed DMA fence does not establish which buffers are safe to write.
  for (lv_draw_buf_t *buf : {&this->first_, &this->second_, &this->third_}) {
    buf->data = nullptr;
    buf->unaligned_data = nullptr;
    buf->data_size = 0;
  }
  this->parent_->stop_ortho_rendering();
  this->mark_failed(message);
}

bool LvglOrtho::present_native_(uint8_t *px_map) {
  // Never continue after a failed swap: LVGL would rotate to a buffer
  // whose DMA ownership may be unknown. Fail-stop before flush_ready.
  if (px_map != this->panel_fbs_[this->next_fb_]) {
    this->stop_native_(LOG_STR("Unexpected native framebuffer rotation; rendering stopped"));
    return false;
  }
  const uint32_t start = micros();
  if (!this->native_dsi_->present_framebuffer(px_map, true)) {
    this->stop_native_(LOG_STR("Native DSI presentation failed; rendering stopped"));
    return false;
  }
  this->next_fb_ = (this->next_fb_ + 1) % 3;
  this->present_us_ += micros() - start;
  this->presents_++;
  return true;
}

void LvglOrtho::report_native_() {
  const uint32_t now = millis();
  const uint32_t elapsed = now - this->report_at_;
  if (elapsed == 0)
    return;
  const auto *stats = lv_draw_ortho_get_stats();
#ifdef ESPHOME_LOG_HAS_VERBOSE
  const uint64_t sync_bytes = stats->sync_bytes_copied - this->last_sync_bytes_;
  // Cumulative counters; window deltas can be calculated from successive lines.
  ESP_LOGV(TAG,
           "ortho detail total: tiles=%u compact_jobs=%u gradient_hits=%u gradient_builds=%u "
           "ppa_wait_ms=%llu turned_KiB=%llu ppa_KiB=%llu",
           (unsigned) stats->tiles, (unsigned) stats->compact_job_used, (unsigned) stats->compact_grad_hits,
           (unsigned) stats->compact_grad_builds, (unsigned long long) (stats->wait_us / 1000),
           (unsigned long long) (stats->bytes_turned / 1024), (unsigned long long) (stats->bytes_handed / 1024));
  ESP_LOGV(
      TAG,
      "native DSI present: %.2f screens/s, %.3f ms/frame, %u successful presents, 0 panel rows copied; sync=%u KiB",
      this->presents_ * 1000.0f / elapsed, this->presents_ ? this->present_us_ / (1000.0f * this->presents_) : 0.0f,
      (unsigned) this->presents_, (unsigned) (sync_bytes / 1024));
#endif
  this->report_at_ = now;
  this->last_sync_bytes_ = stats->sync_bytes_copied;
  this->present_us_ = this->presents_ = 0;
}
#endif

void LvglOrtho::flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
#ifdef USE_LVGL_ORTHO_NATIVE_DSI
  if (instance_ != nullptr && instance_->native_dsi_ != nullptr) {
    // Even if paused mid-refresh, complete the buffer rotation.
    if (instance_->is_failed())
      return;
    if (lv_display_flush_is_last(disp) && !instance_->present_native_(px_map))
      return;
    lv_display_flush_ready(disp);
    return;
  }
#endif
  (void) px_map;
  if (instance_ != nullptr && !instance_->parent_->is_paused()) {
    lv_area_t native;
    lv_draw_ortho_native_area(disp, area, &native);
    instance_->copy_native_(native);
  }
  lv_display_flush_ready(disp);
}

static void draw_block(display::Display *d, int x, int y, int w, int h, const uint8_t *px) {
  d->draw_pixels_at(x, y, w, h, px, display::COLOR_BITNESS_565, false);
}

void LvglOrtho::copy_native_(const lv_area_t &in) {
  lv_area_t a = in;
  if (a.x1 < 0)
    a.x1 = 0;
  if (a.y1 < 0)
    a.y1 = 0;
  if (a.x2 >= this->width_)
    a.x2 = this->width_ - 1;
  if (a.y2 >= this->height_)
    a.y2 = this->height_ - 1;
  if (a.x2 < a.x1 || a.y2 < a.y1)
    return;
  const int32_t w = a.x2 - a.x1 + 1;
  const int32_t h = a.y2 - a.y1 + 1;
  // The display copies by DMA, which reads PSRAM, not the CPU's cache: what
  // LVGL has just drawn must be written back first.
  // Both widths are in pixels. At least half the panel width: copy whole
  // rows in one block rather than repacking. Keep the exact odd-width cutoff.
  if (w * 2 >= this->width_) {
    uint8_t *rows = this->buf_ + (size_t) a.y1 * this->stride_;
    const size_t len = (size_t) h * this->stride_;
    esp_cache_msync(rows, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    draw_block(this->display_, 0, a.y1, this->width_, h, rows);
  } else {
    // Narrow: a column of a turned UI (a clock along one edge). Whole rows
    // would copy the panel's width for it, and a block with gaps between its
    // rows goes out a row at a time, each waiting for the last. So the area
    // is packed into rows of its own and goes out as one block.
    const size_t need = ((size_t) w * h * 2 + LINE - 1) & ~(LINE - 1);
    if (this->scratch_ == nullptr || need > SCRATCH_BYTES) {
      // Large narrow rectangles use the existing whole-row path.
      lv_area_t wide = a;
      wide.x1 = 0;
      wide.x2 = this->width_ - 1;
      this->copy_native_(wide);
      return;
    }
    for (int32_t y = 0; y < h; y++)
      memcpy(this->scratch_ + (size_t) y * w * 2, this->buf_ + (size_t) (a.y1 + y) * this->stride_ + a.x1 * 2,
             (size_t) w * 2);
    esp_cache_msync(this->scratch_, need, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    draw_block(this->display_, a.x1, a.y1, w, h, this->scratch_);
  }
}

}  // namespace esphome::lvgl_ortho

#endif  // USE_LVGL_ORTHO
