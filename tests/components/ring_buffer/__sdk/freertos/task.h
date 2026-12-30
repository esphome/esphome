#pragma once
#include "FreeRTOS.h"

namespace ringbuf_test {
inline TickType_t now = 0;
}  // namespace ringbuf_test

struct TimeOut_t {
  TickType_t start;
};
inline void vTaskSetTimeOutState(TimeOut_t *timeout) { timeout->start = ringbuf_test::now; }
// Like FreeRTOS: leaves the remaining wait, and returns 1 with 0 left once it ran out
inline BaseType_t xTaskCheckForTimeOut(TimeOut_t *timeout, TickType_t *ticks_to_wait) {
  const TickType_t elapsed = ringbuf_test::now - timeout->start;
  if (elapsed >= *ticks_to_wait) {
    *ticks_to_wait = 0;
    return 1;
  }
  *ticks_to_wait -= elapsed;
  timeout->start = ringbuf_test::now;
  return 0;
}
