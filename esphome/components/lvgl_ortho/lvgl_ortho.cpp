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

void LvglOrtho::setup() {
  // The stock LVGL setup owns the original buffer and callbacks until all
  // allocations and matrix support have been verified.
  if (instance_ != nullptr) {
    this->mark_failed(LOG_STR("Only one lvgl_ortho instance is supported"));
    return;
  }
  if (this->parent_->is_failed() || this->display_->is_failed()) {
    this->mark_failed(LOG_STR("LVGL or display unavailable"));
    return;
  }
  this->disp_ = this->parent_->get_disp();
  this->width_ = this->display_->get_native_width();
  this->height_ = this->display_->get_native_height();
  if (this->disp_ == nullptr || this->width_ <= 0 || this->height_ <= 0 ||
      lv_display_get_horizontal_resolution(this->disp_) != this->width_ ||
      lv_display_get_vertical_resolution(this->disp_) != this->height_ ||
      lv_display_get_color_format(this->disp_) != LV_COLOR_FORMAT_RGB565) {
    this->mark_failed(LOG_STR("Expected unrotated RGB565 display"));
    return;
  }
  this->stride_ = static_cast<uint32_t>(this->width_) * 2;
  const size_t size = (static_cast<size_t>(this->stride_) * this->height_ + LINE - 1) & ~(LINE - 1);
  this->buf_ = static_cast<uint8_t *>(heap_caps_aligned_alloc(LINE, size, MALLOC_CAP_SPIRAM));
  if (this->buf_ == nullptr) {
    this->mark_failed(LOG_STR("No PSRAM for Ortho framebuffer"));
    return;
  }
  // Bound the optional renderer to one allocation block and two pipeline tiles.
  // The actual allocation and tile size depend on hardware availability.
  if (!lv_draw_ortho_configure(1, 2, 32768, 4096) || !lv_draw_ortho_init()) {
    heap_caps_free(this->buf_);
    this->buf_ = nullptr;
    this->mark_failed(LOG_STR("Ortho allocation failed; keeping stock LVGL"));
    return;
  }
  // Matrix support must be verified before replacing the stock buffer.
  lv_display_set_rotation(this->disp_, lv_rotation(this->degrees_));
  lv_display_set_matrix_rotation(this->disp_, true);
  if (!lv_display_get_matrix_rotation(this->disp_)) {
    lv_display_set_rotation(this->disp_, LV_DISPLAY_ROTATION_0);
    heap_caps_free(this->buf_);
    this->buf_ = nullptr;
    this->mark_failed(LOG_STR("Matrix rotation unavailable; keeping stock LVGL"));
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
  memset(this->buf_, 0, size);
  lv_display_set_buffers_with_stride(this->disp_, this->buf_, nullptr, size, this->stride_,
                                     LV_DISPLAY_RENDER_MODE_DIRECT);
  instance_ = this;
  lv_display_set_flush_cb(this->disp_, flush_cb);
  lv_obj_invalidate(lv_display_get_screen_active(this->disp_));
}

void LvglOrtho::dump_config() {
  ESP_LOGCONFIG(TAG, "LVGL Ortho:");
  ESP_LOGCONFIG(TAG, "  Rotation: %d degrees", this->degrees_);
  ESP_LOGCONFIG(TAG, "  PPA: %s", YESNO(this->ppa_on_));
  ESP_LOGCONFIG(TAG, "  Cores: %d", this->cores_on_ ? 2 : 1);
  if (!this->is_failed()) {
    const auto *stats = lv_draw_ortho_get_stats();
    ESP_LOGCONFIG(TAG, "  Tile pool: %u bytes (%u blocks), tile: %u bytes", (unsigned) stats->tile_pool_bytes,
                  (unsigned) stats->tile_pool_blocks, (unsigned) stats->tile_bytes);
  }
}

void LvglOrtho::flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t * /*px_map*/) {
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
    if (need > this->scratch_len_) {
      heap_caps_free(this->scratch_);
      this->scratch_ = (uint8_t *) heap_caps_aligned_alloc(LINE, need, MALLOC_CAP_SPIRAM);
      this->scratch_len_ = this->scratch_ != nullptr ? need : 0;
      if (this->scratch_ == nullptr) {
        ESP_LOGE(TAG, "No %u bytes of PSRAM to pack an area; copying whole rows", (unsigned) need);
        lv_area_t wide = a;
        wide.x1 = 0;
        wide.x2 = this->width_ - 1;
        this->copy_native_(wide);
        return;
      }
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
