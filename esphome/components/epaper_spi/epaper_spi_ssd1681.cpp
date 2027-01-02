#include "epaper_spi_ssd1681.h"

#include "esphome/core/log.h"

namespace esphome::epaper_spi {
ESPHOME_LOG_TAG(TAG, "epaper_spi.ssd1681");

bool HOT EPaperSSD1681::transfer_data() {
  if (this->current_data_index_ == 0 && this->send_red_) {
    // Always write the whole new frame to 0x24: the RAM ping-pong the panel's OTP enables swaps 0x24's bank
    // after each refresh, so a window-only write would land on a bank left two frames stale. 0x26 is the
    // previous frame the controller carried over from the last 0x24, so it is left untouched.
    this->x_low_ = 0;
    this->x_high_ = this->width_;
    this->y_low_ = 0;
    this->y_high_ = this->height_;
    if (this->partial_) {
      this->set_window();
      this->send_red_ = false;
    }
  }
  return EPaperSSD1683::transfer_data();
}

void EPaperSSD1681::refresh_screen(bool partial) {
  ESP_LOGV(TAG, "Refresh screen");
  this->cmd_data(0x3C, {partial ? (uint8_t) 0x80 : (uint8_t) 0x01});
  // 0x26 is compared as it is on a partial refresh and ignored on a full one
  this->cmd_data(0x21, {partial ? (uint8_t) 0x00 : (uint8_t) 0x40, (uint8_t) 0x00});
  // Both end with analog and OSC off before the panel goes to sleep
  this->cmd_data(0x22, {partial ? (uint8_t) 0xFF : (uint8_t) 0xF7});
  this->command(0x20);
}

// A partial refresh compares against the image the panel keeps in 0x26, which deep sleep mode 2 discards, so the
// next update after a mode 2 sleep must be a full one even if the cadence was lowered mid-update
void EPaperSSD1681::deep_sleep() {
  EPaperSSD1683::deep_sleep();
  if (!this->is_using_partial_update_())
    this->update_count_ = 0;
}

}  // namespace esphome::epaper_spi
