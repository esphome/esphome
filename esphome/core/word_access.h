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

/// Exactly one aligned 32-bit access that the compiler can never narrow, split, merge or turn into a memcpy;
/// always inlined for IRAM interrupt handlers. On Xtensa that is the l32i/s32i itself: a volatile access would do
/// too, but GCC puts a memw (a write-buffer drain) before every volatile access there.
__attribute__((always_inline)) inline uint32_t word_load(const void *ptr) {
#ifdef __XTENSA__
  uint32_t value;
  // The memory operand orders it after earlier stores to the same word and lets a copy fold its offset into l32i
  __asm__ volatile("l32i %0, %1" : "=r"(value) : "m"(*static_cast<const word_alias_t *>(ptr)));
  return value;
#else
  return *static_cast<const volatile word_alias_t *>(ptr);
#endif
}
__attribute__((always_inline)) inline void word_store(void *ptr, uint32_t value) {
#ifdef __XTENSA__
  // The memory output covers only this word, so unrelated accesses stay free to move around it
  __asm__ volatile("s32i %1, %0" : "=m"(*static_cast<word_alias_t *>(ptr)) : "r"(value));
#else
  *static_cast<volatile word_alias_t *>(ptr) = value;
#endif
}

/// `words` zeroed words: from the 32-bit-only IRAM heap on the original ESP32 or the IRAM left after the code on
/// the ESP8266 when they have room, DRAM otherwise (plain malloc() elsewhere); nullptr if the heap is exhausted,
/// `words` is 0 or its byte size does not fit a size_t, which callers must check. Firmware never frees a block, on
/// any platform: on the ESP8266 it may be IRAM that free() cannot take back, and a caller cannot tell. Word-only
/// buffers live for the whole run.
void *word_only_calloc(size_t words);

/// Bytes of IRAM after the code still free for word_only_calloc() on the ESP8266; 0 elsewhere. Also 0 with the
/// core's IRAM heap (MMU_IRAM_HEAP), which owns that IRAM: 0 then does not mean IRAM is exhausted.
size_t word_only_iram_free();

namespace word_only_internal {
/// Bytes from `addr` up to the next word boundary.
constexpr size_t word_padding(uintptr_t addr) { return (4 - (addr & 3)) & 3; }
/// Bytes from `start` to `end`; 0 when the code already reaches past `end`.
constexpr size_t tail_bytes(uintptr_t start, uintptr_t end) { return start < end ? end - start : 0; }
/// Take `bytes` at `next` when the `left` bytes there hold them, advancing `next`; nullptr otherwise. Never given
/// back.
inline void *bump(char *&next, size_t left, size_t bytes) {
  if (bytes > left)
    return nullptr;
  char *block = next;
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
/// aligned: the words are stored with s32i, which faults on Xtensa at an unaligned address. Unrolled by hand:
/// GCC emits no hardware loop here, so each pass costs a pointer and counter update and a branch.
__attribute__((always_inline)) inline void word_copy_out(void *dst, const void *src, size_t words) {
  auto *out = static_cast<word_alias_t *>(dst);
  const auto *in = static_cast<const uint32_t *>(src);
  for (size_t n = words / 4; n != 0; n--, in += 4, out += 4) {
    const uint32_t a = word_load(in), b = word_load(in + 1), c = word_load(in + 2), d = word_load(in + 3);
    out[0] = a;
    out[1] = b;
    out[2] = c;
    out[3] = d;
  }
  if (words & 2) {
    const uint32_t a = word_load(in), b = word_load(in + 1);
    out[0] = a;
    out[1] = b;
    in += 2;
    out += 2;
  }
  if (words & 1)
    *out = word_load(in);
}

/// Copy whole words from ordinary RAM, which may hold any type but must be 4-byte aligned, into a word-only
/// buffer.
__attribute__((always_inline)) inline void word_copy_in(void *dst, const void *src, size_t words) {
  auto *out = static_cast<uint32_t *>(dst);
  const auto *in = static_cast<const word_alias_t *>(src);
  for (size_t n = words / 4; n != 0; n--, in += 4, out += 4) {
    const uint32_t a = in[0], b = in[1], c = in[2], d = in[3];
    word_store(out, a);
    word_store(out + 1, b);
    word_store(out + 2, c);
    word_store(out + 3, d);
  }
  if (words & 2) {
    const uint32_t a = in[0], b = in[1];
    word_store(out, a);
    word_store(out + 1, b);
    in += 2;
    out += 2;
  }
  if (words & 1)
    word_store(out, *in);
}

}  // namespace esphome
