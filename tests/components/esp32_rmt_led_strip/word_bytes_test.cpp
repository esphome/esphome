#include <gtest/gtest.h>

#include <array>
#include <cstring>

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

struct CopyCase {
  size_t offset;  // source misalignment
  size_t bytes;
};

class WordBytesCopy : public ::testing::TestWithParam<CopyCase> {};

// Every source alignment and tail length: the words hold the bytes in order, zero padded, and nothing past them
TEST_P(WordBytesCopy, MatchesTheBytes) {
  const auto [offset, bytes] = GetParam();
  alignas(uint32_t) uint8_t raw[100];
  for (size_t i = 0; i < sizeof(raw); i++)
    raw[i] = static_cast<uint8_t>(0x10 + i);
  std::array<uint32_t, 24> dst;
  dst.fill(0xA5A5A5A5);
  word_copy_in_bytes(dst.data(), raw + offset, bytes);
  std::array<uint8_t, sizeof(dst)> expected;
  expected.fill(0xA5);
  for (size_t i = 0; i < (bytes + 3) / 4 * 4; i++)
    expected[i] = 0;
  memcpy(expected.data(), raw + offset, bytes);
  EXPECT_EQ(memcmp(dst.data(), expected.data(), sizeof(dst)), 0);
}

INSTANTIATE_TEST_SUITE_P(AlignmentsAndTails, WordBytesCopy,
                         ::testing::Values(CopyCase{0, 0}, CopyCase{0, 8}, CopyCase{0, 9}, CopyCase{0, 11},
                                           CopyCase{1, 8}, CopyCase{1, 10}, CopyCase{2, 7}, CopyCase{2, 12},
                                           CopyCase{3, 5}, CopyCase{3, 16},
                                           // Aligned sources around the unroll by four words: 1-5 words, then 90 B
                                           CopyCase{0, 1}, CopyCase{0, 4}, CopyCase{0, 7}, CopyCase{0, 12},
                                           CopyCase{0, 15}, CopyCase{0, 16}, CopyCase{0, 17}, CopyCase{0, 19},
                                           CopyCase{0, 20}, CopyCase{0, 23}, CopyCase{0, 32}, CopyCase{0, 36},
                                           CopyCase{0, 90}, CopyCase{0, 92}, CopyCase{1, 90}, CopyCase{2, 33}));

}  // namespace esphome::esp32_rmt_led_strip::testing
