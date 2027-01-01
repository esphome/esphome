#pragma once

#include "esphome/core/component.h"
#include "esphome/core/color.h"
#include "esphome/components/display/display_buffer.h"
#include "esphome/components/light/addressable_light.h"

namespace esphome::addressable_light {

class AddressableLightDisplay final : public display::DisplayBuffer {
 public:
  light::AddressableLight *get_light() const { return this->light_; }

  void set_width(int32_t width) { width_ = width; }
  void set_height(int32_t height) { height_ = height; }
  void set_buffer(Color *buffer) { this->addressable_light_buffer_ = buffer; }
  void set_light(light::LightState *state) {
    light_state_ = state;
    light_ = static_cast<light::AddressableLight *>(state->get_output());
  }
  void set_enabled(bool enabled) {
    const uint16_t effect_index = this->light_state_->get_current_effect_index();
    if (enabled) {
      // The display is enabled at boot, so an effect may also have started while it was enabled
      if (!this->enabled_ || effect_index != 0) {
        this->last_effect_index_ = effect_index;
        if (effect_index != 0)
          this->light_state_->make_call().set_effect(uint32_t{0}).perform();
        // Stopping the effect starts a fade, and one may already run; end it, as it would draw over the display
        if (this->light_state_->is_transitioning())
          this->light_state_->make_call().set_transition_length(0).set_publish(false).set_save(false).perform();
      }
    } else if (this->enabled_ && effect_index == 0 && this->light_state_->is_ready()) {
      // Redraws the light, which wipes the display, and restores the previous effect (if any).
      // Nothing is drawn yet when on_boot runs before the light's setup.
      this->light_state_->make_call().set_effect(uint32_t{this->last_effect_index_}).perform();
    }
    this->enabled_ = enabled;
  }
  bool get_enabled() { return enabled_; }

  /// Code generation passes a lambda with no captures.
  using pixel_mapper_t = int (*)(int32_t x, int32_t y);
  void set_pixel_mapper(pixel_mapper_t pixel_mapper_f) { this->pixel_mapper_f_ = pixel_mapper_f; }
  void display();

  display::DisplayType get_display_type() override { return display::DisplayType::DISPLAY_TYPE_COLOR; }

 protected:
  int get_width_internal() override;
  int get_height_internal() override;
  void draw_absolute_pixel_internal(int x, int y, Color color) override;
  void update() override;

  light::LightState *light_state_;
  light::AddressableLight *light_;
  bool enabled_{true};
  uint16_t last_effect_index_{0};  // 0 for no effect
  int32_t width_;
  int32_t height_;
  Color *addressable_light_buffer_{nullptr};
  pixel_mapper_t pixel_mapper_f_{nullptr};
};
}  // namespace esphome::addressable_light
