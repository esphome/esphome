#include "esphome/core/word_access.h"
#include "esphome/core/defines.h"

#include <cstdlib>

#ifdef USE_ESP32_VARIANT_ESP32
#include <esp_heap_caps.h>
#endif

// The ESP8266's IRAM after the code: unused unless the core's own IRAM heap (the 48K "SECHEAP_SHARED" layout) or
// the SDK's (disabled by the core) claims it
#if defined(USE_ESP8266) && !defined(MMU_IRAM_HEAP)
#define ESPHOME_WORD_ONLY_IRAM_TAIL
#ifndef MMU_IRAM_SIZE
#error "MMU_IRAM_SIZE comes from the Arduino core's MMU build flags"
#endif
// Linker symbols from the core's eagle.app.v6.common.ld.h, declared as mmu_iram.h does
extern "C" void _text_end(void);  // NOLINT(readability-identifier-naming)
extern "C" void _lit4_end(void);  // NOLINT(readability-identifier-naming)
#endif

namespace esphome {

#ifdef ESPHOME_WORD_ONLY_IRAM_TAIL
static constexpr uintptr_t IRAM_START = 0x40100000;  // XCHAL_INSTRAM1_VADDR
static constexpr uintptr_t IRAM_END = IRAM_START + MMU_IRAM_SIZE;
// The flash cache is the top MMU_ICACHE_SIZE of the 64 KB block (the 3216 layout's second heap sits between):
// the tail must end before it
static_assert(IRAM_END + MMU_ICACHE_SIZE <= IRAM_START + 0x10000, "IRAM would reach the flash cache");
// Next free word of the tail; 0 until the first allocation
static uintptr_t s_iram_next;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static uintptr_t iram_next() {
  if (s_iram_next == 0) {
    s_iram_next = word_only_internal::iram_tail_start(reinterpret_cast<uintptr_t>(&_text_end),
                                                      reinterpret_cast<uintptr_t>(&_lit4_end));
  }
  return s_iram_next;
}

size_t word_only_iram_free() { return IRAM_END - iram_next(); }
#else
size_t word_only_iram_free() { return 0; }
#endif

void *word_only_calloc(size_t words) {
#if defined(USE_ESP32_VARIANT_ESP32)
  auto *buf = static_cast<uint32_t *>(heap_caps_malloc(words * 4, MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL));
#elif defined(ESPHOME_WORD_ONLY_IRAM_TAIL)
  iram_next();
  auto *buf = reinterpret_cast<uint32_t *>(word_only_internal::bump(s_iram_next, IRAM_END, words * 4));
  if (buf == nullptr)
    buf = static_cast<uint32_t *>(malloc(words * 4));  // NOLINT(cppcoreguidelines-no-malloc)
#else
  auto *buf = static_cast<uint32_t *>(malloc(words * 4));  // NOLINT(cppcoreguidelines-no-malloc)
#endif
  // Not calloc()/memset(): they may use byte stores
  if (buf != nullptr) {
    for (size_t i = 0; i < words; i++)
      word_store(buf + i, 0);
  }
  return buf;
}

}  // namespace esphome
