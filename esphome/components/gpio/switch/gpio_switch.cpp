#include "gpio_switch.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::gpio {

ESPHOME_LOG_TAG(TAG, "switch.gpio");

float GPIOSwitch::get_setup_priority() const { return setup_priority::HARDWARE; }
void GPIOSwitch::setup() {
  bool initial_state = this->get_initial_state_with_restore_mode().value_or(false);

  // write state before setup unless the pin kept it across the reset
  if (!this->pin_->is_held())
    this->control(initial_state);
  this->pin_->setup();
  // write after setup again for other IOs
  this->control(initial_state);
}
void GPIOSwitch::dump_config() {
  LOG_SWITCH("", "GPIO Switch", this);
  LOG_PIN("  Pin: ", this->pin_);
#ifdef USE_GPIO_SWITCH_INTERLOCK
  if (!this->interlock_.empty()) {
    ESP_LOGCONFIG(TAG, "  Interlocks:");
    for (auto *lock : this->interlock_) {
      if (lock == this)
        continue;
      ESP_LOGCONFIG(TAG, "    %s", LOG_STR_ARG(lock->get_log_name()));
    }
  }
#endif
}
void GPIOSwitch::write_state(bool state) {
#ifdef USE_GPIO_SWITCH_INTERLOCK
  // The wait is keyed by the Switch pointer, so that another member of the group can cancel it
  Switch *const self = this;
  if (state != this->inverted_) {
    // Turning ON, check interlocking

    bool found = false;
    for (auto *lock : this->interlock_) {
      if (lock == this)
        continue;

      // This switch was turned on last, so a lock that still waits must not turn on
      App.scheduler.cancel_timeout(lock);
      if (lock->state) {
        lock->turn_off();
        found = true;
      }
    }
    if (found && this->interlock_wait_time_ != 0) {
      App.scheduler.set_timeout(self, this->interlock_wait_time_, [this, state] {
        // A timeout keyed by a pointer also runs for a failed component
        if (this->is_failed())
          return;
        // Don't write directly, call the function again
        // (some other switch may have changed state while we were waiting)
        this->write_state(state);
      });
      return;
    }
  } else if (this->interlock_wait_time_ != 0) {
    // If we are switched off during the interlock wait time, cancel any pending
    // re-activations
    App.scheduler.cancel_timeout(self);
  }
#endif

  this->pin_->digital_write(state);
  this->publish_state(state);
}

}  // namespace esphome::gpio
