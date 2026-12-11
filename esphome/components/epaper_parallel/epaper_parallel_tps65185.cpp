#include "esphome/core/defines.h"

#include "epaper_parallel_tps65185.h"

#if defined(USE_ESP32_VARIANT_ESP32S3) && defined(USE_EPAPER_PARALLEL_TPS65185)

#include "esphome/core/gpio_pin.h"
#include "esphome/core/log.h"

namespace esphome::epaper_parallel {

ESPHOME_LOG_TAG(TAG, "epaper_parallel");

void EPaperParallelTPS65185::setup_control_() {
  setup_output_pin(this->oe_pin_, false);
  setup_output_pin(this->mode_pin_, false);
}

uint8_t EPaperParallelTPS65185::configure_bus_(esp_lcd_rgb_panel_config_t &config) {
  config.hsync_gpio_num = static_cast<gpio_num_t>(this->le_pin_);
  config.de_gpio_num = static_cast<gpio_num_t>(this->sph_pin_);
  // STV is active in the first line
  this->start_bits_ = INVERTED_BIT | (INVERTED_BIT << 16);
  return this->stv_pin_;
}

bool EPaperParallelTPS65185::power_good_() const {
  return this->pmic_->get_power_state() == tps65185::PowerState::POWER_STATE_GOOD;
}

bool EPaperParallelTPS65185::power_failed_() const {
  return this->pmic_->get_power_state() == tps65185::PowerState::POWER_STATE_FAILED;
}

void EPaperParallelTPS65185::set_panel_outputs_(bool on) {
  if (this->oe_pin_ != nullptr)
    this->oe_pin_->digital_write(on);
  if (this->mode_pin_ != nullptr)
    this->mode_pin_->digital_write(on);
}

void EPaperParallelTPS65185::dump_control_config_() {
  ESP_LOGCONFIG(TAG, "  LE pin: %u, STV pin: %u", this->le_pin_, this->stv_pin_);
  LOG_PIN("  OE Pin: ", this->oe_pin_);
  LOG_PIN("  MODE Pin: ", this->mode_pin_);
}

}  // namespace esphome::epaper_parallel
#endif  // USE_ESP32_VARIANT_ESP32S3 && USE_EPAPER_PARALLEL_TPS65185
