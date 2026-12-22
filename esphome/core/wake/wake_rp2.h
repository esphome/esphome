#pragma once

#include "esphome/core/defines.h"

#ifdef USE_RP2

#include "esphome/core/hal.h"

#include <hardware/sync.h>
#include <pico/time.h>

namespace esphome {

inline void wake_scheduler_threadsafe() {
  g_main_loop_woke = true;
  __sev();
}

inline void wake_loop_any_context() {
  // Set the wake-requested flag BEFORE the SEV so the consumer is guaranteed
  // to see it on its next gate check.
  wake_request_set();
  wake_scheduler_threadsafe();
}

inline void wake_loop_threadsafe() { wake_loop_any_context(); }

/// Nothing to set up or drain on this platform (see Application::setup() and scheduler_tick_()).
inline void wake_setup() {}
__attribute__((always_inline)) inline void wake_before_tick() {}

/// RP2040 wakeable delay uses file-scope state (alarm callback + flag) — defined in wake_rp2.cpp.
namespace internal {
void wakeable_delay(uint32_t ms);
}  // namespace internal

}  // namespace esphome

#endif  // USE_RP2
