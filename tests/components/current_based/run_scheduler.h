#pragma once

#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::current_based::testing {

// Lets the scheduler run its timeouts for `ms`. It also sets the loop clock to millis().
inline void run_scheduler(uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) {
    App.scheduler.call(millis());
    delay(5);
  }
  App.scheduler.call(millis());  // a delay past the end must not skip a timeout that is due
}

}  // namespace esphome::current_based::testing
