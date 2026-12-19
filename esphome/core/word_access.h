#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/core/defines.h"

#ifdef USE_ESP32
#include <esp_memory_utils.h>
#endif

// Instruction RAM on the ESP8266 and the original ESP32 allows only aligned 32-bit loads and stores; an 8 or 16-bit
// access raises LoadStoreError. Buffers placed there (in its spare room when it has some, DRAM otherwise) are only
// ever accessed through these helpers.

#ifdef USE_ESP8266_IRAM_WORD_DATA
/// Static word-only data: linked into spare IRAM when it fits, into .bss otherwise.
#define ESPHOME_IRAM_WORD_DATA __attribute__((section(".iram.word_data"), aligned(4)))
#else
#define ESPHOME_IRAM_WORD_DATA __attribute__((aligned(4)))
#endif

namespace esphome {

/// Volatile, so the compiler can never narrow, split or merge the access.
inline uint32_t word_load(const void *ptr) { return *static_cast<const volatile uint32_t *>(ptr); }
inline void word_store(void *ptr, uint32_t value) { *static_cast<volatile uint32_t *>(ptr) = value; }

/// `words` zeroed words from the 32-bit-only IRAM heap on the original ESP32 when it has room, DRAM otherwise
/// (plain malloc() elsewhere); nullptr if the heap is exhausted. Release with free().
void *word_only_calloc(size_t words);

/// `count` zeroed elements from word_only_calloc().
template<typename T> T *word_only_alloc(size_t count) {
  static_assert(sizeof(T) % 4 == 0, "word-only buffers hold whole words");
  return static_cast<T *>(word_only_calloc(count * (sizeof(T) / 4)));
}

/// Copy whole words out of a word-only buffer into ordinary RAM.
inline void word_copy_out(uint32_t *dst, const void *src, size_t words) {
  const auto *in = static_cast<const uint32_t *>(src);
  for (size_t i = 0; i < words; i++)
    dst[i] = word_load(in + i);
}

/// True if ptr is in the 32-bit-only instruction RAM, for placement logs.
inline bool word_buffer_in_iram(const void *ptr) {
#ifdef USE_ESP32
  return esp_ptr_in_iram(ptr);
#else
  return false;
#endif
}

}  // namespace esphome
