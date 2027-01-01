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
    // on_boot may call this before the light's setup, when nothing is drawn yet
    if (this->light_state_->is_ready()) {
      const uint16_t effect_index = this->light_state_->get_current_effect_index();
      // The display is enabled at boot, so an effect may also have started while it was enabled
      if (enabled && (!this->enabled_ || effect_index != 0)) {
        this->last_effect_index_ = effect_index;
        this->light_state_->make_call().set_effect(uint32_t{0}).perform();
        // The light's default fade would draw over the display. Cut it short, but not to 0: only a transition
        // leaves the strip at full brightness, so that the display is visible with the light off.
        if (this->light_state_->is_transitioning())
          this->light_state_->make_call().set_transition_length(1).set_publish(false).set_save(false).perform();
      } else if (!enabled && this->enabled_ && effect_index == 0) {
        // Redraws the light, which wipes the display, and restores the previous effect (if any)
        this->light_state_->make_call().set_effect(uint32_t{this->last_effect_index_}).perform();
      }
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
