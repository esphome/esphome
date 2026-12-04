#include "button.h"
#include "esphome/core/log.h"

#include <type_traits>

namespace esphome::button {

ESPHOME_LOG_TAG(TAG, "button");

namespace {
struct PressListener {
  Button *button;
  Callback<void()> callback;
};
// callback_block_append copies entries with memcpy
static_assert(std::is_trivially_copyable_v<PressListener>);
CallbackBlockHeader *press_listeners = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace

void Button::add_press_listener(Button *button, Callback<void()> callback) {
  PressListener entry{button, callback};
  callback_block_append(press_listeners, &entry, sizeof(entry));
}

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
  // YAML on_press automations always run before listeners added at run time
#ifdef USE_BUTTON_PRESS_DISPATCH
  button_press_dispatch(this);
#endif
  if (press_listeners != nullptr) {
    auto *it = reinterpret_cast<PressListener *>(press_listeners + 1);
    for (auto *end = it + press_listeners->size; it != end; ++it) {
      if (it->button == this)
        it->callback.call();
    }
  }
}

}  // namespace esphome::button
