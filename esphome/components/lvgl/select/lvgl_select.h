#pragma once

#include <utility>

#include "esphome/components/select/select.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

namespace esphome::lvgl {

class LVGLSelect final : public select::Select, public Component {
 public:
  LVGLSelect(LvSelectable *widget, lv_anim_enable_t anim, bool restore)
      : widget_(widget), anim_(anim), restore_(restore) {}

  void setup() override {
    this->set_options_();
#ifdef USE_LVGL_SELECT_PREFERENCES
    if (this->restore_) {
      size_t index;
      this->pref_ = this->make_entity_preference<size_t>();
      if (this->pref_.load(&index))
        this->widget_->set_selected_index(index, LV_ANIM_OFF);
    }
#endif
    this->publish();
    lv_obj_add_event_cb(
        this->widget_->obj,
        [](lv_event_t *e) {
          auto *it = static_cast<LVGLSelect *>(lv_event_get_user_data(e));
          it->set_options_();
        },
        LV_EVENT_REFRESH, this);
    auto lamb = [](lv_event_t *e) {
      auto *self = static_cast<LVGLSelect *>(lv_event_get_user_data(e));
      self->publish();
    };
    lv_obj_add_event_cb(this->widget_->obj, lamb, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(this->widget_->obj, lamb, lv_update_event, this);
  }

  void publish() {
    auto index = this->widget_->get_selected_index();
    this->publish_state(index);
#ifdef USE_LVGL_SELECT_PREFERENCES
    if (this->restore_) {
      this->pref_.save(&index);
    }
#endif
  }

 protected:
  void control(size_t index) override {
    this->widget_->set_selected_index(index, this->anim_);
    // The update event fires the widget's on_value/on_update triggers
    lv_obj_send_event(this->widget_->obj, lv_update_event, nullptr);
  }
  void set_options_() { this->traits.set_options(this->widget_->get_options()); }

  LvSelectable *widget_;
  lv_anim_enable_t anim_;
  bool restore_;
#ifdef USE_LVGL_SELECT_PREFERENCES
  ESPPreferenceObject pref_{};
#endif
};

}  // namespace esphome::lvgl
