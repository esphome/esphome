#include "epaper_spi_sticky.h"

#include "esphome/core/gpio.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::epaper_spi {

ESPHOME_LOG_TAG(TAG, "epaper_spi.sticky");

// The SSD2677 takes about 5.5 ms to raise the busy line after its reset; the SSD1677 lowers it within 2 ms
static constexpr uint32_t DETECT_DELAY_MS = 20;

template<typename V1, typename V2> void EPaperSticky<V1, V2>::setup() {
  this->setup_pins_();
  this->reset_pin_->digital_write(false);
  delay(this->reset_duration_);
  this->reset_pin_->digital_write(true);
  delay(DETECT_DELAY_MS);
  // The busy pin is configured active high, as the SSD1677 drives it
  this->version_2_ = this->busy_pin_->digital_read();
  EPaperBase *chosen = this->version_2_ ? static_cast<EPaperBase *>(&this->v2_) : static_cast<EPaperBase *>(&this->v1_);
#ifdef USE_ESP32
  // The SSD2677's busy signal is active low
  if (this->version_2_ && this->busy_pin_->is_internal())
    static_cast<InternalGPIOPin *>(this->busy_pin_)->set_inverted(true);
#endif
  chosen->set_dc_pin(this->dc_pin_);
  chosen->set_reset_pin(this->reset_pin_);
  chosen->set_busy_pin(this->busy_pin_);
#if EPAPER_SPI_ENABLE_PIN_COUNT > 0
  for (auto *pin : this->enable_pins_)
    chosen->register_enable_pin(pin);
#endif
  chosen->set_reset_duration(this->reset_duration_);
  chosen->set_full_update_every(this->full_update_every_);
  // Only for its configuration dump: this display's interval runs the updates
  chosen->set_update_interval(this->get_update_interval());
  chosen->set_transform(this->transform_);
  chosen->set_rotation(this->rotation_);
  chosen->set_spi_parent(this->parent_);
  chosen->set_cs_pin(this->cs_);
  chosen->set_data_rate(this->data_rate_);
  chosen->set_mode(this->mode_);
  chosen->set_release_device(this->release_device_);
  chosen->set_write_only(this->write_only_);
#ifdef USE_SPI_PSRAM_DMA
  chosen->set_psram_dma(this->psram_dma_);
#endif
  // The driver's update draws the pages or writer of this display, which pass the pixels back to it
  chosen->set_auto_clear(false);
  chosen->set_writer([this](Display &) { this->do_update_(); });
  chosen->setup();
  if (chosen->is_failed()) {
    this->mark_failed(LOG_STR("Panel driver setup failed"));
    return;
  }
  this->active_ = chosen;
}

// The chosen driver isn't registered as a component, so its loop runs from here while it updates. This loop being
// enabled is what tells LVGL the display is busy.
template<typename V1, typename V2> void EPaperSticky<V1, V2>::loop() {
  if (this->active_ == nullptr) {
    this->disable_loop();
    return;
  }
  this->active_->loop();
  // The driver isn't registered, so its warning, such as a busy timeout, is shown as this display's
  if (this->active_->status_has_warning()) {
    if (!this->status_has_warning())
      this->status_set_warning(LOG_STR("Panel driver warning"));
  } else {
    this->status_clear_warning();
  }
  if (!this->active_->is_updating())
    this->disable_loop();
}

template<typename V1, typename V2> void EPaperSticky<V1, V2>::update() {
  if (this->active_ == nullptr)
    return;
  this->active_->update();
  this->enable_loop();
}

template<typename V1, typename V2> void EPaperSticky<V1, V2>::fill(Color color) {
  // A clipped fill goes pixel by pixel, through this display's clipping
  if (this->get_clipping().is_set()) {
    EPaperBase::fill(color);
    return;
  }
  if (this->active_ != nullptr)
    this->active_->fill(color);
}

template<typename V1, typename V2> void EPaperSticky<V1, V2>::on_safe_shutdown() {
  if (this->active_ != nullptr)
    this->active_->on_safe_shutdown();
}

template<typename V1, typename V2> void EPaperSticky<V1, V2>::dump_config() {
  ESP_LOGCONFIG(TAG, "Seeed reTerminal Sticky: version %d panel", this->version_2_ ? 2 : 1);
  if (this->active_ != nullptr)
    this->active_->dump_config();
}

// Only the variant a model uses, so a monochrome build has no gray4 driver
#ifdef USE_EPAPER_SPI_STICKY_MONO
template class EPaperSticky<EPaperSSD1677, EPaperSSD2677>;
#endif
#ifdef USE_EPAPER_SPI_STICKY_GRAY4
template class EPaperSticky<EPaperSSD1677Gray4, EPaperSSD2677Gray4>;
#endif

}  // namespace esphome::epaper_spi
