#pragma once
#include "FreeRTOS.h"

namespace ringbuf_test {
inline TickType_t now = 0;
}  // namespace ringbuf_test

inline TickType_t xTaskGetTickCount() { return ringbuf_test::now; }
