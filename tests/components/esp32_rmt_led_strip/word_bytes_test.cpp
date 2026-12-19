#include <gtest/gtest.h>

#include <array>
#include <cstring>

#include "esphome/components/esp32_rmt_led_strip/word_bytes.h"

namespace esphome::esp32_rmt_led_strip::testing {

// The frame copy in write_state(): a whole-word color buffer copied with word_copy(), then read back a byte at a time
// by the encoder. A full 90 B frame, and lengths that leave a partial last word.
class WordFrame : public ::testing::TestWithParam<size_t> {};

TEST_P(WordFrame, EncoderReadsTheCopiedBytes) {
  const size_t bytes = GetParam();
  alignas(uint32_t) std::array<uint8_t, 92> colors{};
  for (size_t i = 0; i < colors.size(); i++)
    colors[i] = static_cast<uint8_t>(0x10 + i * 7);
  std::array<uint32_t, 24> rmt_buf;
  rmt_buf.fill(0xA5A5A5A5);
  const size_t words = (bytes + 3) / 4;
  word_copy(rmt_buf.data(), colors.data(), words);
  for (size_t i = 0; i < bytes; i++)
    EXPECT_EQ(word_byte_at(rmt_buf.data(), i), colors[i]) << "index " << i;
  // Nothing past the frame's words is written
  EXPECT_EQ(rmt_buf[words], 0xA5A5A5A5u);
}

INSTANTIATE_TEST_SUITE_P(Lengths, WordFrame, ::testing::Values(size_t{90}, size_t{15}, size_t{4}, size_t{1}));

}  // namespace esphome::esp32_rmt_led_strip::testing
