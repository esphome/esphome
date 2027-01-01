#pragma once

#include "epaper_spi_gray4.h"
#include "epaper_spi_uc8179.h"

namespace esphome::epaper_spi {

/**
 * Four-level grayscale for UC8179 panels such as the Waveshare 7.5" V2 (EPD_7in5_V2).
 *
 * The framebuffer packs 2 bits per pixel (4 per byte, most significant pixel first, 0 = black,
 * 3 = white). Each pixel's level is split across the controller's two 1-bit RAM planes.
 *
 * The panel setting in the model's init sequence selects the waveform:
 * - From OTP: the panel's own grayscale waveform, selected by forcing the temperature register as in
 *   the Waveshare EPD_7IN5_V2_Init_4Gray example. Not every panel has this waveform; without it, dark
 *   gray shows as black and light gray as white.
 * - From registers: waveform tables sent in the init sequence, for panels without the OTP waveform.
 *
 * Neither waveform has a partial form, so every update is a full refresh.
 */
class EPaperUC8179Gray4 : public EPaperGray4<EPaperUC8179> {
 public:
  using EPaperGray4::EPaperGray4;

 protected:
  static constexpr uint8_t CMD_BOOSTER_SOFT_START = 0x06;
  // Forced temperature that selects the OTP four-level waveform
  static constexpr uint8_t TSSET_GRAY4 = 0x5F;

  bool transfer_data() override;
};

}  // namespace esphome::epaper_spi
