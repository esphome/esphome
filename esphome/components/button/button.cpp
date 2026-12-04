#include "button.h"
#include "esphome/core/log.h"

namespace esphome::button {

ESPHOME_LOG_TAG(TAG, "button");

// Function implementation of LOG_BUTTON macro to reduce code size
void log_button(const char *tag, const char *prefix, const char *type, Button *obj) {
  if (!log_entity_header(tag, prefix, type, obj)) {
    return;
  }
  LOG_ENTITY_ICON(tag, prefix, *obj);
}

void Button::press() {
  ESP_LOGV(TAG, "'%s' Pressed.", LOG_STR_ARG(this->get_log_name()));
  this->press_action();
#ifdef USE_BUTTON_PRESS_DISPATCH
  if (this->has_dispatch_calls_())
    button_press_dispatch(this);
#endif
  this->press_callback_.call();
}

}  // namespace esphome::button
