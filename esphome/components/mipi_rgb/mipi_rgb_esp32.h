#pragma once

#if defined(USE_ESP32_VARIANT_ESP32S3) || defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S31)
#include "mipi_rgb_base.h"
#include "esphome/components/display/display_color_utils.h"
#include <esp_lcd_panel_rgb.h>

namespace esphome::mipi_rgb {

class MipiRgb : public MipiRgbBase {
 public:
  using MipiRgbBase::MipiRgbBase;
#ifdef USE_ESP32_VARIANT_ESP32S3
  void loop() override {
    if (this->handle_ != nullptr)
      esp_lcd_rgb_panel_restart(this->handle_);
  }
#endif
  void fill(Color color) override;
  void draw_pixel_at(int x, int y, Color color) override;

 protected:
  void common_setup_() override;
  void flush_dirty_() override;
  void draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr, display::ColorBitness bitness,
                            bool big_endian, int x_offset, int y_offset, int x_pad) override;

  void write_to_display_(int x_start, int y_start, int w, int h, const uint8_t *ptr, int x_offset, int y_offset,
                         int x_pad);
  bool check_buffer_();
  /// Pack a colour as the 565 value the panel's byte order expects in memory.
  uint16_t to_panel_565_(Color color) const {
    const uint16_t rgb565 = display::ColorUtil::color_to_565(color);
    return this->big_endian_ ? convert_big_endian(rgb565) : rgb565;
  }
  void mark_dirty_(int x_start, int y_start, int w, int h);

  uint16_t *buffer_{nullptr};
  uint16_t x_low_{1};
  uint16_t y_low_{1};
  uint16_t x_high_{0};
  uint16_t y_high_{0};

  esp_lcd_panel_handle_t handle_{};
  uint16_t *fb_{nullptr};
};

}  // namespace esphome::mipi_rgb
#endif
