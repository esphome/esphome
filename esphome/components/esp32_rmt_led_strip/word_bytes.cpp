#include "word_bytes.h"

namespace esphome::esp32_rmt_led_strip {

void word_copy_in_bytes(uint32_t *dst, const uint8_t *src, size_t bytes) {
  const size_t words = bytes / 4;
  if (reinterpret_cast<uintptr_t>(src) % 4 == 0) {
    // Aligned source: one load and one store per word
    const auto *in = reinterpret_cast<const word_alias_t *>(src);
    for (size_t i = 0; i < words; i++)
      word_store(dst + i, in[i]);
  } else {
    for (size_t i = 0; i < words; i++) {
      const uint8_t *b = src + i * 4;
      word_store(dst + i, uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24);
    }
  }
  // The last word, zero padded
  if (const size_t rest = bytes % 4; rest > 0) {
    const uint8_t *tail = src + words * 4;
    uint32_t word = 0;
    for (size_t i = 0; i < rest; i++)
      word |= uint32_t(tail[i]) << (i * 8);
    word_store(dst + words, word);
  }
}

}  // namespace esphome::esp32_rmt_led_strip
