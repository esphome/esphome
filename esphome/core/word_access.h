#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

// Instruction RAM on the ESP8266 and the original ESP32 allows only aligned 32-bit loads and stores; an 8 or 16-bit
// access raises LoadStoreError. Buffers placed there (in its spare room when it has some, DRAM otherwise) are only
// ever accessed through these helpers.

namespace esphome {

/// May alias any 4-byte storage (pointer slots, RMT symbols).
using word_alias_t = uint32_t __attribute__((may_alias));

/// Volatile, so the compiler can never narrow, split or merge the access; always inlined for IRAM interrupt handlers.
__attribute__((always_inline)) inline uint32_t word_load(const void *ptr) {
  return *static_cast<const volatile word_alias_t *>(ptr);
}
__attribute__((always_inline)) inline void word_store(void *ptr, uint32_t value) {
  *static_cast<volatile word_alias_t *>(ptr) = value;
}

/// `words` zeroed words from the 32-bit-only IRAM heap on the original ESP32 when it has room, internal DRAM
/// otherwise (plain malloc() elsewhere); nullptr if the heap is exhausted, which callers must check. Release with
/// free(), except on the ESP8266: there a block from the IRAM left after the code can never be freed, so word-only
/// buffers there must live for the whole run.
void *word_only_calloc(size_t words);

/// Bytes of IRAM after the code still free for word_only_calloc() on the ESP8266; 0 elsewhere.
size_t word_only_iram_free();

namespace word_only_internal {
/// First word after the IRAM code: the end of .text1 or of .lit4, whichever is later, rounded up to a word.
constexpr uintptr_t iram_tail_start(uintptr_t text_end, uintptr_t lit4_end) {
  return ((text_end > lit4_end ? text_end : lit4_end) + 3) & ~uintptr_t{3};
}
/// Take `bytes` from [`next`, `end`) and advance `next`; 0 when they do not fit. Blocks are never given back.
inline uintptr_t bump(uintptr_t &next, uintptr_t end, size_t bytes) {
  if (bytes > end - next)
    return 0;
  uintptr_t block = next;
  next += bytes;
  return block;
}
}  // namespace word_only_internal

/// `count` zeroed elements from word_only_calloc(); only uint32_t and pointer slots, which are always accessed whole.
template<typename T> T *word_only_alloc(size_t count) {
  static_assert(std::is_same_v<T, uint32_t> || std::is_pointer_v<T>, "word-only buffers hold uint32_t or pointers");
  return static_cast<T *>(word_only_calloc(count * (sizeof(T) / 4)));
}

/// Copy whole words out of a word-only buffer into ordinary RAM, which may hold any type but must be 4-byte
/// aligned: the words are stored with s32i, which faults on Xtensa at an unaligned address.
__attribute__((always_inline)) inline void word_copy_out(void *dst, const void *src, size_t words) {
  auto *out = static_cast<word_alias_t *>(dst);
  const auto *in = static_cast<const uint32_t *>(src);
  for (size_t i = 0; i < words; i++)
    out[i] = word_load(in + i);
}

/// Copy whole words from ordinary RAM, which may hold any type but must be 4-byte aligned, into a word-only
/// buffer.
__attribute__((always_inline)) inline void word_copy_in(void *dst, const void *src, size_t words) {
  auto *out = static_cast<uint32_t *>(dst);
  const auto *in = static_cast<const word_alias_t *>(src);
  for (size_t i = 0; i < words; i++)
    word_store(out + i, in[i]);
}

}  // namespace esphome
