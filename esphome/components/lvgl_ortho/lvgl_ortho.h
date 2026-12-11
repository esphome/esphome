#pragma once

#include "esphome/core/defines.h"

#ifdef USE_LVGL_ORTHO

#include "esphome/components/display/display.h"
#include "esphome/components/lvgl/lvgl_esphome.h"
#include "esphome/core/component.h"

#include <lvgl.h>

#ifdef USE_LVGL_ORTHO_NATIVE_DSI
#include "esphome/components/mipi_dsi/mipi_dsi.h"
#endif

namespace esphome::lvgl_ortho {

class LvglOrtho : public Component {
 public:
  void set_parent(lvgl::LvglComponent *parent) { this->parent_ = parent; }
  void set_display(display::Display *display) { this->display_ = display; }
  void set_rotation(int degrees) { this->degrees_ = degrees; }
  void set_ppa(bool ppa) { this->ppa_ = ppa; }
  void set_cores(int cores) { this->cores_ = cores; }

#ifdef USE_LVGL_ORTHO_NATIVE_DSI
  void set_native_dsi(mipi_dsi::MipiDsi *panel) { this->native_dsi_ = panel; }
#endif

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR - 1; }

 protected:
  static LvglOrtho *instance_;
  static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map);
  void copy_native_(const lv_area_t &in);
  void fail_setup_(const LogString *message);
#ifdef USE_LVGL_ORTHO_NATIVE_DSI
  bool prepare_native_();
  bool present_native_(uint8_t *px_map);
  void stop_native_(const LogString *message);
  void report_native_();
  mipi_dsi::MipiDsi *native_dsi_{nullptr};
  void *panel_fbs_[3]{};
  lv_draw_buf_t second_{};
  lv_draw_buf_t third_{};
  uint8_t next_fb_{1};
  uint32_t presents_{0}, present_us_{0};
  uint64_t last_sync_bytes_{0};
  uint32_t report_at_{0};
#endif

  lvgl::LvglComponent *parent_{nullptr};
  display::Display *display_{nullptr};
  lv_display_t *disp_{nullptr};
  int degrees_{0};
  int cores_{1};
  bool ppa_{true};
  bool ppa_on_{false};
  bool cores_on_{false};
  int32_t width_{0}, height_{0};
  uint32_t stride_{0};
  // Boot-lifetime buffers: LVGL retains buf_ and the flush callback uses
  // instance_. Releasing these requires detaching LVGL and quiescing rendering
  // and DMA first. The pinned renderer has no complete deinitialization API.
  // Setup failure frees an unregistered buf_; scratch_ is bounded and allocated once.
  lv_draw_buf_t first_{};
  uint8_t *buf_{nullptr};
  uint8_t *scratch_{nullptr};
};

}  // namespace esphome::lvgl_ortho

#endif  // USE_LVGL_ORTHO
