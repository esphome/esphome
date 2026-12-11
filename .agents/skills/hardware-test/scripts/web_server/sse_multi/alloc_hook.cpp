// Heap allocation counter: ESP8266 wraps malloc/calloc/realloc at link time, ESP-IDF uses the heap alloc hook.
#include "alloc_hook.h"
#include "esphome/core/defines.h"
#ifdef USE_ESP8266
#include <Arduino.h>
extern "C" {
volatile uint32_t g_alloc_count = 0;
void *__real_malloc(size_t size);              // NOLINT
void *__real_calloc(size_t n, size_t size);    // NOLINT
void *__real_realloc(void *ptr, size_t size);  // NOLINT
void *IRAM_ATTR __wrap_malloc(size_t size) {   // NOLINT
  g_alloc_count = g_alloc_count + 1;
  return __real_malloc(size);
}
void *IRAM_ATTR __wrap_calloc(size_t n, size_t size) {  // NOLINT
  g_alloc_count = g_alloc_count + 1;
  return __real_calloc(n, size);
}
void *IRAM_ATTR __wrap_realloc(void *ptr, size_t size) {  // NOLINT
  g_alloc_count = g_alloc_count + 1;
  return __real_realloc(ptr, size);
}
}
uint32_t probe_free_heap() { return ESP.getFreeHeap(); }  // NOLINT(readability-static-accessed-through-instance)
uint32_t probe_sys_min_heap() { return 0; }
uint32_t probe_largest_block() {
  return ESP.getMaxFreeBlockSize();  // NOLINT(readability-static-accessed-through-instance)
}
uint32_t probe_min_stack() { return ESP.getFreeContStack(); }  // NOLINT(readability-static-accessed-through-instance)
#endif
#ifdef USE_ESP32
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
extern "C" {
#ifdef CONFIG_HEAP_USE_HOOKS
volatile uint32_t g_alloc_count = 0;
#else
volatile uint32_t g_alloc_count = UINT32_MAX;  // no heap hooks (see ssec2.yaml): allocs not measured
#endif
void IRAM_ATTR esp_heap_trace_alloc_hook(void *ptr, size_t size, uint32_t caps) { g_alloc_count = g_alloc_count + 1; }
void IRAM_ATTR esp_heap_trace_free_hook(void *ptr) {}
}
uint32_t probe_free_heap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
uint32_t probe_sys_min_heap() { return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL); }
uint32_t probe_largest_block() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); }
// Called from the main loop task
uint32_t probe_min_stack() { return uxTaskGetStackHighWaterMark(nullptr); }
#endif
