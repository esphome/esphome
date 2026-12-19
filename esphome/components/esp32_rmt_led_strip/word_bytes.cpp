#include "word_bytes.h"

namespace esphome::esp32_rmt_led_strip {

void word_copy_in_bytes(uint32_t *dst, const uint8_t *src, size_t bytes) {
  for (; bytes >= 4; bytes -= 4, src += 4)
    word_store(dst++, uint32_t(src[0]) | uint32_t(src[1]) << 8 | uint32_t(src[2]) << 16 | uint32_t(src[3]) << 24);
  if (bytes > 0) {
    uint32_t word = 0;
    for (size_t i = 0; i < bytes; i++)
      word |= uint32_t(src[i]) << (i * 8);
    word_store(dst, word);
  }
}

}  // namespace esphome::esp32_rmt_led_strip
