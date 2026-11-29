// The 16-bit path for outputs that show more than 8 bits per channel. It is kept out of
// esp_color_correction.cpp so the 8-bit path every light uses compiles exactly as before,
// and builds that never call it do not link it.
#include "esp_color_correction.h"

namespace esphome::light {

uint8_t ESPColorCorrection::gamma_uncorrect_16_(uint16_t target) const {
  if (this->gamma_table_ == nullptr)
    return (target + 128) / 257;
  if (target == 0)
    return 0;
  uint8_t lo = gamma_table_reverse_search(this->gamma_table_, target);
  if (lo >= 255)
    return 255;
  uint16_t a = progmem_read_uint16(&this->gamma_table_[lo]);
  uint16_t b = progmem_read_uint16(&this->gamma_table_[lo + 1]);
  return (target - a <= b - target) ? lo : lo + 1;
}

uint8_t ESPColorCorrection::color_uncorrect_channel_16(uint8_t channel, uint16_t level) const {
  const uint8_t max_brightness = this->max_brightness_[channel];
  if (max_brightness == 0 || this->local_brightness_ == 0)
    return 0;
#ifdef USE_LIGHT_POWER_ESTIMATION
  // Undo the limit first, as color_correct_channel_16() applied it last
  if (level != 0 && this->power_brightness_ != 255)
    level = std::min<uint32_t>((uint32_t(level) << 8) / (this->power_brightness_ + 1), 65535);
#endif
  uint32_t uncorrected = this->gamma_uncorrect_16_(level) * 255UL;
  uint32_t res = ((uncorrected / max_brightness) * 255UL) / this->local_brightness_;
  return static_cast<uint8_t>(std::min(res, uint32_t(255)));
}

}  // namespace esphome::light
