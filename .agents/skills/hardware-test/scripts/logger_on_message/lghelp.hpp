#pragma once
#include <cstring>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#ifdef USE_ESP32
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#endif
#ifdef USE_ESP8266
#include <Esp.h>
#endif

static const char LG_PGM_TAG[] PROGMEM = "pgm.tag";

// Copy up to n-1 bytes, stopping at NUL, replacing non-printables (a dangling pointer may hold anything)
inline void lg_safe_copy(char *out, size_t n, const char *in) {
  size_t i = 0;
  for (; i + 1 < n; i++) {
    char c = in[i];
    if (c == 0)
      break;
    out[i] = (c >= 32 && c < 127) ? c : '?';
  }
  out[i] = 0;
}

// Log an ERROR with a tag that lives on this stack frame, then scribble over it
__attribute__((noinline)) inline void lg_err_stack_tag() {
  volatile char t[16];
  const char *src = "stk.err";
  for (int i = 0; i < 8; i++)
    t[i] = src[i];
  ESP_LOGE((const char *) t, "e-stack");
  for (int i = 0; i < 15; i++)
    t[i] = 'Z';
  t[15] = 0;
}

inline uint32_t lg_free_heap() {
#ifdef USE_ESP32
  return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
#else
  return ESP.getFreeHeap();
#endif
}

inline uint32_t lg_cycles() {
#ifdef USE_ESP32
  return esp_cpu_get_cycle_count();
#else
  return ESP.getCycleCount();
#endif
}

inline uint32_t lg_cpu_mhz() {
#ifdef USE_ESP32
  return esp_rom_get_cpu_ticks_per_us();
#else
  return ESP.getCpuFreqMHz();
#endif
}
