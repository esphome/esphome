#include "esphome/core/word_access.h"
#include "esphome/core/defines.h"

#include <cstdint>
#include <cstdlib>

#ifdef USE_ESP32_VARIANT_ESP32
#include <esp_heap_caps.h>
#endif

// The ESP8266's IRAM after the code: unused unless the core's own IRAM heap (the 48K "SECHEAP_SHARED" layout) or
// the SDK's (disabled by the core) claims it. In the 48K layout it is also what the core's mmu_sec_heap() hands
// to custom code; nothing in ESPHome uses that, and custom code that does must not run with this allocator.
#if defined(USE_ESP8266) && !defined(MMU_IRAM_HEAP)
#define ESPHOME_WORD_ONLY_IRAM_TAIL
#ifndef MMU_IRAM_SIZE
#error "MMU_IRAM_SIZE comes from the Arduino core's MMU build flags"
#endif
// Linker symbols from the core's eagle.app.v6.common.ld.h: the ends of the IRAM code and its literals. Declared
// as functions, the way the core's mmu_iram.h declares _text_end, so the two declarations agree.
// Redundant after mmu_iram.h in the 48K layouts
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming,readability-redundant-declaration)
extern "C" void _text_end();
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" void _lit4_end();
#endif

namespace esphome {

#ifdef ESPHOME_WORD_ONLY_IRAM_TAIL
static constexpr uintptr_t WORD_IRAM_START = 0x40100000;  // XCHAL_INSTRAM1_VADDR
static constexpr uintptr_t WORD_IRAM_END = WORD_IRAM_START + MMU_IRAM_SIZE;
#ifdef MMU_ICACHE_SIZE
static constexpr uintptr_t ICACHE_SIZE = MMU_ICACHE_SIZE;
#else
// Older cores' builders pass only MMU_IRAM_SIZE; the cache is then the core's default 32 KB
static constexpr uintptr_t ICACHE_SIZE = 0x8000;
#endif
// The flash cache is the top ICACHE_SIZE of the 64 KB block (the 3216 layout's second heap sits between): the
// tail must end before it
static_assert(WORD_IRAM_END + ICACHE_SIZE <= WORD_IRAM_START + 0x10000, "IRAM would reach the flash cache");
// Next free byte of the tail, started on the first use. Kept as a pointer from the linker symbol, so no address
// is ever made from an integer.
static char *&iram_next() {
  static char *next = nullptr;
  if (next == nullptr) {
    char *text_end = reinterpret_cast<char *>(&_text_end);
    char *lit4_end = reinterpret_cast<char *>(&_lit4_end);
    char *code_end =
        reinterpret_cast<uintptr_t>(lit4_end) > reinterpret_cast<uintptr_t>(text_end) ? lit4_end : text_end;
    next = code_end + word_only_internal::word_padding(reinterpret_cast<uintptr_t>(code_end));
  }
  return next;
}

// What is left of the tail
static size_t iram_left() {
  return word_only_internal::tail_bytes(reinterpret_cast<uintptr_t>(iram_next()), WORD_IRAM_END);
}

size_t word_only_iram_free() { return iram_left(); }
#else
size_t word_only_iram_free() { return 0; }
#endif

void *word_only_calloc(size_t words) {
  // No block for nothing (rather than malloc(0)'s implementation-defined one) or for a count whose byte size wraps
  if (words == 0 || words > SIZE_MAX / sizeof(uint32_t))
    return nullptr;
  const size_t bytes = words * sizeof(uint32_t);
#if defined(USE_ESP32_VARIANT_ESP32)
  auto *buf = static_cast<uint32_t *>(heap_caps_malloc(bytes, MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL));
#else
#ifdef ESPHOME_WORD_ONLY_IRAM_TAIL
  const size_t left = iram_left();
  auto *buf = static_cast<uint32_t *>(word_only_internal::bump(iram_next(), left, bytes));
#else
  uint32_t *buf = nullptr;
#endif
  // DRAM when the tail has no room (and everywhere without one)
  if (buf == nullptr)
    buf = static_cast<uint32_t *>(malloc(bytes));  // NOLINT(cppcoreguidelines-no-malloc)
#endif
  // Not calloc()/memset(): they may use byte stores
  if (buf != nullptr) {
    for (size_t i = 0; i < words; i++)
      word_store(buf + i, 0);
  }
  return buf;
}

}  // namespace esphome
