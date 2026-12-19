#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/remote_transmitter/rmt_half_words.h"

namespace esphome::remote_transmitter::testing {

union Half {
  struct {
    uint16_t duration : 15;
    uint16_t level : 1;
  };
  uint16_t val;
};

static std::vector<uint16_t> unpack(const RmtHalfWords<Half> &buf) {
  std::vector<uint16_t> out;
  out.reserve(buf.size());
  RmtHalfReader reader(buf.data());
  for (size_t i = 0; i < buf.size(); i++)
    out.push_back(reader.at(i));
  return out;
}

TEST(RmtHalfWords, PacksLowHalfFirst) {
  RmtHalfWords<Half> buf;
  buf.push_back({.duration = 0x1234, .level = 1});
  buf.push_back({.duration = 0x0567, .level = 0});
  ASSERT_EQ(buf.size(), 2u);
  EXPECT_EQ(word_load(buf.data()), (0x0567u << 16) | 0x9234u);
}

TEST(RmtHalfWords, OddCountKeepsTheUpperHalfZero) {
  RmtHalfWords<Half> buf;
  for (uint16_t v : {1, 2, 3})
    buf.push_back({.duration = v, .level = 0});
  EXPECT_EQ(unpack(buf), (std::vector<uint16_t>{1, 2, 3}));
  EXPECT_EQ(word_load(static_cast<const uint32_t *>(buf.data()) + 1), 3u);
}

TEST(RmtHalfWords, GrowsPastReserveAndKeepsCapacity) {
  RmtHalfWords<Half> buf;
  buf.reserve(3);
  EXPECT_EQ(buf.capacity(), 4u);
  std::vector<uint16_t> expected;
  expected.reserve(41);
  for (uint16_t v = 1; v <= 41; v++) {
    buf.push_back({.duration = v, .level = static_cast<uint16_t>(v & 1)});
    expected.push_back(v | (v & 1) << 15);
  }
  EXPECT_EQ(unpack(buf), expected);
  EXPECT_FALSE(buf.failed());
  const size_t capacity = buf.capacity();
  EXPECT_GE(capacity, 41u);
  buf.clear();
  EXPECT_EQ(buf.size(), 0u);
  EXPECT_EQ(buf.capacity(), capacity);
  buf.push_back({.duration = 7, .level = 0});
  EXPECT_EQ(unpack(buf), (std::vector<uint16_t>{7}));
}

TEST(RmtHalfReader, PairIsTheStoredWord) {
  RmtHalfWords<Half> buf;
  for (uint16_t v : {0x111, 0x222, 0x333, 0x444})
    buf.push_back({.duration = v, .level = 0});
  RmtHalfReader reader(buf.data());
  EXPECT_EQ(reader.pair(0), (0x222u << 16) | 0x111u);
  EXPECT_EQ(reader.pair(2), (0x444u << 16) | 0x333u);
}

// Every start parity: halves read in order from an odd or even index round-trip whatever was pushed
class RmtHalfReaderOffset : public ::testing::TestWithParam<size_t> {};

TEST_P(RmtHalfReaderOffset, ReadsEveryHalfFromTheStart) {
  RmtHalfWords<Half> buf;
  std::vector<uint16_t> expected;
  for (uint16_t v = 1; v <= 9; v++) {
    buf.push_back({.duration = v, .level = static_cast<uint16_t>(v & 1)});
    expected.push_back(v | (v & 1) << 15);
  }
  const size_t start = GetParam();
  RmtHalfReader reader(buf.data());
  std::vector<uint16_t> read;
  for (size_t i = start; i < buf.size(); i++)
    read.push_back(reader.at(i));
  EXPECT_EQ(read, std::vector<uint16_t>(expected.begin() + start, expected.end()));
}

INSTANTIATE_TEST_SUITE_P(Starts, RmtHalfReaderOffset, ::testing::Values(0, 1, 2, 3));

}  // namespace esphome::remote_transmitter::testing
