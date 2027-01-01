#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <tuple>
#include <vector>

#include "esphome/components/esp32_rmt_led_strip/word_bytes.h"
#include "esphome/core/word_access.h"

namespace esphome::esp32_rmt_led_strip::testing {

namespace {

constexpr uint32_t BIT0 = 0x00100020;
constexpr uint32_t BIT1 = 0x00200010;
constexpr uint32_t UNWRITTEN = 0xDEADBEEF;

std::array<uint8_t, 92> colors() {
  std::array<uint8_t, 92> data{};
  for (size_t i = 0; i < data.size(); i++)
    data[i] = static_cast<uint8_t>(0x10 + i * 7);
  return data;
}

// What the one-byte-per-call encoder sent: 8 symbols per byte, most significant bit first
std::vector<uint32_t> one_byte_per_call(const uint8_t *bytes, size_t size) {
  std::vector<uint32_t> stream;
  stream.reserve(size * RMT_SYMBOLS_PER_BYTE);
  for (size_t i = 0; i < size * RMT_SYMBOLS_PER_BYTE; i++)
    stream.push_back((bytes[i / 8] & (0x80 >> (i % 8))) ? BIT1 : BIT0);
  return stream;
}

}  // namespace

// A frame copied into the RMT word buffer with word_copy(), then encoded the way the RMT driver calls the encoder:
// each call gets symbols_free symbols and starts where the last one stopped, often mid-word
class EncodeFrame : public ::testing::TestWithParam<std::tuple<size_t, size_t>> {};

TEST_P(EncodeFrame, MatchesOneBytePerCall) {
  const auto [size, symbols_free] = GetParam();
  // Word aligned, as the production color buffer is (align=4)
  alignas(uint32_t) const auto src = colors();
  std::array<uint32_t, 24> rmt_buf;
  rmt_buf.fill(0xA5A5A5A5);
  const size_t words = (size + 3) / 4;
  word_copy(rmt_buf.data(), src.data(), words);
  // Nothing past the frame's words is written
  EXPECT_EQ(rmt_buf[words], 0xA5A5A5A5u);

  std::vector<uint32_t> stream;
  std::vector<uint32_t> chunk(symbols_free + 1);
  for (size_t index = 0; index < size;) {
    std::fill(chunk.begin(), chunk.end(), UNWRITTEN);
    const size_t bytes = encode_bytes(rmt_buf.data(), size, index, symbols_free, chunk.data(), BIT0, BIT1);
    // As many whole bytes as fit
    ASSERT_EQ(bytes, std::min(size - index, symbols_free / RMT_SYMBOLS_PER_BYTE));
    // Never past symbols_free, and only what it returned
    EXPECT_EQ(chunk[bytes * RMT_SYMBOLS_PER_BYTE], UNWRITTEN);
    stream.insert(stream.end(), chunk.begin(), chunk.begin() + bytes * RMT_SYMBOLS_PER_BYTE);
    index += bytes;
  }
  EXPECT_EQ(stream, one_byte_per_call(src.data(), size));
}

INSTANTIATE_TEST_SUITE_P(FramesAndRoom, EncodeFrame,
                         ::testing::Combine(::testing::Values(size_t{90}, size_t{15}, size_t{4}, size_t{1}),
                                            ::testing::Values(size_t{8}, size_t{9}, size_t{31}, size_t{64},
                                                              size_t{1000})));

}  // namespace esphome::esp32_rmt_led_strip::testing
