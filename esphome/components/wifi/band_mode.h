#pragma once

#include "esphome/core/defines.h"
#ifdef USE_WIFI_BAND_MODE_SELECT
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/wake.h"
#ifdef USE_OTA
#include "esphome/components/ota/ota_backend.h"
#endif

namespace esphome::wifi {

// A web upload can start on another task. Hold the lock throughout the radio operation, including on rollback.
template<typename Change> bool try_band_change(Change &&change) {
#ifdef USE_OTA
  ota::UpdateLock lock;
  if (!lock.try_acquire())
    return false;
#endif
  change();
  return true;
}

// A long loop_interval must not leave scan or connection events queued past the rollback timeout.
template<typename T, uint8_t SIZE> class BandModeEventQueue final : public LockFreeQueue<T, SIZE> {
 public:
  bool push(T *event) {
    if (!LockFreeQueue<T, SIZE>::push(event))
      return false;
    wake_loop_threadsafe();
    return true;
  }
};

}  // namespace esphome::wifi
#endif
