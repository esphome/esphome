#include "esphome/core/word_access.h"
#include "esphome/core/defines.h"

#include <cstdlib>

#ifdef USE_ESP32_VARIANT_ESP32
#include <esp_heap_caps.h>
#endif

namespace esphome {

void *word_only_calloc(size_t words) {
  const size_t bytes = words * 4;
  // Nothing to allocate: no block, rather than malloc(0)'s implementation-defined one. Checks the byte count the
  // allocators get, so a count that wraps to 0 is refused too.
  if (bytes == 0)
    return nullptr;
#ifdef USE_ESP32_VARIANT_ESP32
  auto *buf = static_cast<uint32_t *>(heap_caps_malloc(bytes, MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL));
#else
  auto *buf = static_cast<uint32_t *>(malloc(bytes));  // NOLINT(cppcoreguidelines-no-malloc)
#endif
  // Not calloc()/memset(): they may use byte stores
  if (buf != nullptr) {
    for (size_t i = 0; i < words; i++)
      word_store(buf + i, 0);
  }
  return buf;
}

}  // namespace esphome
