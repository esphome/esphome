#include "it8951_pixels.h"

#include "it8951_defs.h"

namespace esphome::it8951 {

bool plan_flush(int x_start, int y_start, int w, int h, int x_offset, int y_offset, int x_pad, uint8_t transform,
                uint16_t panel_width, uint16_t panel_height, FlushPlan &plan) {
  const bool swap_xy = (transform & TRANSFORM_SWAP_XY) != 0;
  const bool mirror_x = (transform & TRANSFORM_MIRROR_X) != 0;
  const bool mirror_y = (transform & TRANSFORM_MIRROR_Y) != 0;

  // Native size and top-left corner: swap, then mirror. Both keep the block axis-aligned.
  const int nw = swap_xy ? h : w;
  const int nh = swap_xy ? w : h;
  int nx = swap_xy ? y_start : x_start;
  int ny = swap_xy ? x_start : y_start;
  if (mirror_x)
    nx = panel_width - nx - nw;
  if (mirror_y)
    ny = panel_height - ny - nh;

  // LVGL rounds its areas up, so a stripe along the far edge can overhang the panel
  const int clip_left = std::max(0, -nx);
  const int clip_top = std::max(0, -ny);
  const int clipped_w = std::min(nx + nw, static_cast<int>(panel_width)) - std::max(nx, 0);
  const int clipped_h = std::min(ny + nh, static_cast<int>(panel_height)) - std::max(ny, 0);
  if (clipped_w <= 0 || clipped_h <= 0)
    return false;

  // One native step moves the source index by one pixel or one source line, depending on the swap; a mirrored axis
  // starts from its far end and walks backwards.
  const int32_t stride = x_offset + w + x_pad;
  int32_t column_step = swap_xy ? stride : 1;
  int32_t row_step = swap_xy ? 1 : stride;
  int32_t origin = y_offset * stride + x_offset;
  if (mirror_x) {
    origin += (nw - 1) * column_step;
    column_step = -column_step;
  }
  if (mirror_y) {
    origin += (nh - 1) * row_step;
    row_step = -row_step;
  }
  origin += clip_left * column_step + clip_top * row_step;

  plan.x = static_cast<uint16_t>(nx + clip_left);
  plan.y = static_cast<uint16_t>(ny + clip_top);
  plan.w = static_cast<uint16_t>(clipped_w);
  plan.h = static_cast<uint16_t>(clipped_h);
  plan.origin = origin;
  plan.column_step = column_step;
  plan.row_step = row_step;
  return true;
}

}  // namespace esphome::it8951
