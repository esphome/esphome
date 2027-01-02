#pragma once

#ifdef USE_HOST
#include "../sdl_esphome.h"
#include "esphome/components/touchscreen/touchscreen.h"

namespace esphome::sdl {

class SdlTouchscreen final : public touchscreen::Touchscreen, public Parented<Sdl> {
 public:
  void setup() override {
    this->x_raw_max_ = this->display_->get_width();
    this->y_raw_max_ = this->display_->get_height();
  }

  void update_touches() override {
    // mouse_pressed latches a click that has already ended, so it is still reported for one poll.
    if (this->parent_->mouse_down || this->parent_->mouse_pressed) {
      this->parent_->mouse_pressed = false;
      add_raw_touch_position_(0, this->parent_->mouse_x, this->parent_->mouse_y);
    }
  }
};

}  // namespace esphome::sdl
#endif
