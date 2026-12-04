#pragma once

#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"

namespace esphome::button {

class Button;
void log_button(const char *tag, const char *prefix, const char *type, Button *obj);

#define LOG_BUTTON(prefix, type, obj) log_button(TAG, prefix, LOG_STR_LITERAL(type), obj)

#define SUB_BUTTON(name) \
 protected: \
  button::Button *name##_button_{nullptr}; \
\
 public: \
  void set_##name##_button(button::Button *button) { this->name##_button_ = button; }

/** Base class for all buttons.
 *
 * A button is just a momentary switch that does not have a state, only a trigger.
 */
class Button : public EntityBase {
 public:
  /** Press this button. This is called by the front-end.
   *
   * For implementing buttons, please override press_action.
   */
  void press();

  /** Add a callback for presses.
   *
   * @param callback The void() callback.
   */
  template<typename F>
  ESPDEPRECATED("Add the listener from to_code with button.register_press_listener() instead, which needs no RAM. "
                "Removed in 2027.7.0",
                "2027.1.0")
  void add_on_press_callback(F &&callback) {
    this->press_callback_.add(std::forward<F>(callback));
  }

 protected:
  /** You should implement this virtual method if you want to create your own button.
   */
  virtual void press_action() = 0;

  // Only for the deprecated add_on_press_callback(): a null pointer unless one is added
  LazyCallbackManager<void()> press_callback_{};
};

#ifdef USE_BUTTON_PRESS_DISPATCH
/// Generated from the YAML on_press automations and the listeners added in codegen: runs those of b.
void button_press_dispatch(Button *b);
#endif

/// Calls the codegen-generated Fn(this) on a press; the hub and any publish are baked into Fn.
template<auto Fn> class ApplyButton final : public Button {
 public:
  // Not "= default": placement new would zero-fill .bss that is already zero.
  ApplyButton() {}

 protected:
  void press_action() override { Fn(this); }
};

}  // namespace esphome::button
