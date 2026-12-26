#pragma once

#include "epaper_spi.h"
#include "epaper_spi_ssd1677.h"
#include "epaper_spi_ssd1677_gray4.h"
#include "epaper_spi_ssd2677.h"

#include "esphome/core/defines.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

namespace esphome::epaper_spi {

/**
 * The Seeed reTerminal Sticky's panel, which has an SSD1677 on version 1 and an SSD2677 on version 2. Out of reset,
 * both drive the busy line: low when idle on the SSD1677, high on the SSD2677. setup() reads it to choose the driver,
 * sets up only that one, and passes the drawing calls and updates on to it. The pages, writer, auto clear and test
 * card stay with this display, and the chosen driver draws them through it.
 */
template<typename V1, typename V2> class EPaperSticky : public EPaperBase {
 public:
  EPaperSticky(const char *name, uint16_t width, uint16_t height, const uint8_t *v1_init_sequence,
               size_t v1_init_sequence_length, const uint8_t *v2_init_sequence, size_t v2_init_sequence_length)
      : EPaperBase(name, width, height),
        v1_(name, width, height, v1_init_sequence, v1_init_sequence_length),
        v2_(name, width, height, v2_init_sequence, v2_init_sequence_length) {}

#ifdef USE_SENSOR
  // Only the SSD2677 chooses its waveform from a temperature
  void set_temperature_sensor(sensor::Sensor *temperature_sensor) {
    this->v2_.set_temperature_sensor(temperature_sensor);
  }
#endif

  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;
  void on_safe_shutdown() override;

  DisplayType get_display_type() override { return this->v1_.get_display_type(); }
  void fill(Color color) override;
  // The clipping is set on this display, so it is checked here: the driver's own is empty
  void draw_pixel_at(int x, int y, Color color) override {
    if (this->active_ != nullptr && !this->is_point_clipped(x, y))
      this->active_->draw_pixel_at(x, y, color);
  }
  int get_width() override { return this->active_ != nullptr ? this->active_->get_width() : EPaperBase::get_width(); }
  int get_height() override {
    return this->active_ != nullptr ? this->active_->get_height() : EPaperBase::get_height();
  }
  bool pixel_axes_swapped() const override {
    return this->active_ != nullptr ? this->active_->pixel_axes_swapped() : EPaperBase::pixel_axes_swapped();
  }
  void set_rotation(DisplayRotation rotation) override {
    EPaperBase::set_rotation(rotation);
    if (this->active_ != nullptr)
      this->active_->set_rotation(rotation);
  }
  // These hide EPaperBase's, which would answer for this display rather than the chosen driver
  bool is_updating() const { return this->active_ != nullptr && this->active_->is_updating(); }
  void request_full_update() {
    if (this->active_ != nullptr)
      this->active_->request_full_update();
  }
  void set_full_update_every(uint8_t full_update_every) {
    EPaperBase::set_full_update_every(full_update_every);
    if (this->active_ != nullptr)
      this->active_->set_full_update_every(full_update_every);
  }
  // True once setup() has found a version 2 panel
  bool is_version_2() const { return this->version_2_; }

 protected:
  void draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr, ColorBitness bitness,
                            bool big_endian, int x_offset, int y_offset, int x_pad) override {
    // A clipped block goes pixel by pixel, through draw_pixel_at()
    if (this->get_clipping().is_set()) {
      EPaperBase::draw_pixels_internal(x_start, y_start, w, h, ptr, bitness, big_endian, x_offset, y_offset, x_pad);
    } else if (this->active_ != nullptr) {
      this->active_->draw_pixels_internal(x_start, y_start, w, h, ptr, bitness, big_endian, x_offset, y_offset, x_pad);
    }
  }

  // This display's own state machine never runs: the chosen driver's does
  bool transfer_data() override { return true; }
  void refresh_screen(bool partial) override {}
  void power_on() override {}
  void power_off() override {}
  void deep_sleep() override {}

  V1 v1_;
  V2 v2_;
  EPaperBase *active_{nullptr};
  bool version_2_{false};
};

using EPaperStickyMono = EPaperSticky<EPaperSSD1677, EPaperSSD2677>;
using EPaperStickyGray4 = EPaperSticky<EPaperSSD1677Gray4, EPaperSSD2677Gray4>;

}  // namespace esphome::epaper_spi
