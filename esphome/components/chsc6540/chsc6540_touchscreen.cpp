#include "chsc6540_touchscreen.h"
#include "esphome/core/helpers.h"

namespace esphome::chsc6540 {

void CHSC6540Touchscreen::setup() {
  if (this->reset_pin_ != nullptr) {
    // The controller needs time after reset before it answers on I2C.
    this->disable_loop();
    pulse_reset(this->reset_pin_, {.low_ms = 20});
    this->set_timeout(200, [this] {
      this->continue_setup_();
      this->enable_loop();
    });
  } else {
    this->continue_setup_();
  }
}

void CHSC6540Touchscreen::continue_setup_() {
  if (this->interrupt_pin_ != nullptr) {
    this->interrupt_pin_->setup();
    this->attach_interrupt_(this->interrupt_pin_, gpio::INTERRUPT_FALLING_EDGE);
  }
  if (this->x_raw_max_ == this->x_raw_min_) {
    this->x_raw_max_ = this->swap_x_y_ ? this->display_->get_native_height() : this->display_->get_native_width();
  }
  if (this->y_raw_max_ == this->y_raw_min_) {
    this->y_raw_max_ = this->swap_x_y_ ? this->display_->get_native_width() : this->display_->get_native_height();
  }

  // Informational only: some modules do not answer this read until the first touch.
  uint8_t chip_id;
  if (this->read_byte(CHSC6540_REG_CHIP_ID, &chip_id)) {
    ESP_LOGD(TAG, "Chip ID: 0x%02X", chip_id);
  }
}

void CHSC6540Touchscreen::update_touches() {
  uint8_t data[CHSC6540_REPORT_LEN];
  // On a failed read (the controller may NAK while idle), keep any active touch instead of reporting a
  // release. The touch timeout or the next poll retries; a valid zero-count report ends the touch.
  if (!this->read_bytes(CHSC6540_REG_REPORT, data, sizeof(data))) {
    this->skip_update_ = true;
    return;
  }

  if ((data[CHSC6540_REPORT_POINTS] & 0x0F) == 0) {
    return;
  }

  uint16_t x = encode_uint16(data[CHSC6540_REPORT_X_HIGH] & 0x0F, data[CHSC6540_REPORT_X_LOW]);
  uint16_t y = encode_uint16(data[CHSC6540_REPORT_Y_HIGH] & 0x0F, data[CHSC6540_REPORT_Y_LOW]);
  ESP_LOGV(TAG, "Raw touch: x=%u y=%u", x, y);
  this->add_raw_touch_position_(0, x, y);
}

void CHSC6540Touchscreen::dump_config() {
  ESP_LOGCONFIG(TAG,
                "CHSC6540 Touchscreen:\n"
                "  Touch timeout: %d\n"
                "  x_raw_max_: %d\n"
                "  y_raw_max_: %d",
                this->touch_timeout_, this->x_raw_max_, this->y_raw_max_);
  LOG_I2C_DEVICE(this);
  LOG_PIN("  Interrupt Pin: ", this->interrupt_pin_);
  LOG_PIN("  Reset Pin: ", this->reset_pin_);
}

}  // namespace esphome::chsc6540
