#include <gtest/gtest.h>

#include <array>

#include "esphome/components/esp32_rmt_led_strip/word_bytes.h"

namespace esphome::esp32_rmt_led_strip::testing {

TEST(WordBytes, CopyInPadsTheLastWord) {
  const uint8_t src[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  std::array<uint32_t, 3> dst;
  dst.fill(0xFFFFFFFF);
  word_copy_in_bytes(dst.data(), src, sizeof(src));
  EXPECT_EQ(dst[0], 0x04030201u);
  EXPECT_EQ(dst[1], 0x00000605u);
  EXPECT_EQ(dst[2], 0xFFFFFFFFu);
}

TEST(WordBytes, CopyInFromUnalignedSource) {
  alignas(uint32_t) const uint8_t raw[] = {0xEE, 0x11, 0x22, 0x33, 0x44};
  uint32_t dst = 0;
  word_copy_in_bytes(&dst, raw + 1, 4);
  EXPECT_EQ(dst, 0x44332211u);
}

TEST(WordBytes, ByteAtMatchesCopyIn) {
  const uint8_t src[] = {10, 20, 30, 40, 50, 60, 70};
  std::array<uint32_t, 2> buf{};
  word_copy_in_bytes(buf.data(), src, sizeof(src));
  for (size_t i = 0; i < sizeof(src); i++)
    EXPECT_EQ(word_byte_at(buf.data(), i), src[i]) << "index " << i;
  EXPECT_EQ(word_byte_at(buf.data(), 7), 0);
}

}  // namespace esphome::esp32_rmt_led_strip::testing
