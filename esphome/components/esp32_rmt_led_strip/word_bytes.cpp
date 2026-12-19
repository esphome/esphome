#include "word_bytes.h"

namespace esphome::esp32_rmt_led_strip {

// One whole-word store. word_store() is volatile, which makes GCC put a memw (a full write-buffer drain) before
// every store; a frame copy does not need that, so on Xtensa this emits the s32i directly.
static inline void store_word(uint32_t *dst, uint32_t word) {
#ifdef __XTENSA__
  __asm__ volatile("s32i %0, %1, 0" : : "r"(word), "r"(dst) : "memory");
#else
  word_store(dst, word);
#endif
}

void word_copy_in_bytes(uint32_t *dst, const uint8_t *src, size_t bytes) {
  const size_t words = bytes / 4;
  if (reinterpret_cast<uintptr_t>(src) % 4 == 0) {
    // Aligned source: one load and one store per word
    const auto *in = reinterpret_cast<const word_alias_t *>(src);
    for (size_t i = 0; i < words; i++)
      store_word(dst + i, in[i]);
  } else {
    for (size_t i = 0; i < words; i++) {
      const uint8_t *b = src + i * 4;
      store_word(dst + i, uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24);
    }
  }
  // The last word, zero padded
  if (const size_t rest = bytes % 4; rest > 0) {
    const uint8_t *tail = src + words * 4;
    uint32_t word = 0;
    for (size_t i = 0; i < rest; i++)
      word |= uint32_t(tail[i]) << (i * 8);
    store_word(dst + words, word);
  }
}

}  // namespace esphome::esp32_rmt_led_strip
