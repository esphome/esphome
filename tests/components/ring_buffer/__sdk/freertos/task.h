#pragma once
#include "FreeRTOS.h"

namespace ringbuf_test {
inline TickType_t now = 0;
inline unsigned tick_queries = 0;
}  // namespace ringbuf_test

inline TickType_t xTaskGetTickCount() {
  ++ringbuf_test::tick_queries;
  return ringbuf_test::now;
}
