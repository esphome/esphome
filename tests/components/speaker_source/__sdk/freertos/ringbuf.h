#pragma once

#include "FreeRTOS.h"
#include <cstddef>

struct StaticRingbuffer_t {
  uint8_t *storage;
  size_t capacity;
};
using RingbufHandle_t = StaticRingbuffer_t *;
enum RingbufferType_t { RINGBUF_TYPE_BYTEBUF };

inline size_t xRingbufferGetMaxItemSize(RingbufHandle_t) { return 0; }
