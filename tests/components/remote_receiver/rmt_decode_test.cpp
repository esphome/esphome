#include <gtest/gtest.h>

#include <cstdint>
#include <tuple>
#include <vector>

#include "esphome/components/remote_receiver/rmt_decode.h"

namespace esphome::remote_receiver::testing {

namespace {

// rmt_symbol_word_t's layout
union Symbol {
  struct {
    uint16_t duration0 : 15;
    uint16_t level0 : 1;
    uint16_t duration1 : 15;
    uint16_t level1 : 1;
  };
  uint32_t val;
};

constexpr uint32_t TICKS_PER_TEN_US = 10;  // 1 MHz
constexpr uint32_t IDLE_US = 10000;

Symbol sym(uint16_t d0, bool l0, uint16_t d1, bool l1) {
  Symbol s{};
  s.duration0 = d0;
  s.level0 = l0;
  s.duration1 = d1;
  s.level1 = l1;
  return s;
}

// The decode loop as it was, one push_back per pulse
std::vector<int32_t> reference(const std::vector<Symbol> &items, uint32_t filter_ticks, int32_t multiplier) {
  std::vector<int32_t> temp;
  bool prev_level = false;
  bool idle_level = false;
  uint32_t prev_length = 0;
  auto to_us = [](uint32_t ticks) { return (ticks * 10) / TICKS_PER_TEN_US; };
  for (const Symbol &item : items) {
    if (item.duration0 == 0u) {
      break;
    } else if ((bool(item.level0) == prev_level) || (item.duration0 < filter_ticks)) {
      prev_length += item.duration0;
    } else {
      if (prev_length >= filter_ticks) {
        if (prev_level) {
          temp.push_back(to_us(prev_length) * multiplier);
        } else {
          temp.push_back(-int32_t(to_us(prev_length)) * multiplier);
        }
      }
      prev_level = bool(item.level0);
      prev_length = item.duration0;
    }
    idle_level = !bool(item.level0);
    if (item.duration1 == 0u) {
      break;
    } else if ((bool(item.level1) == prev_level) || (item.duration1 < filter_ticks)) {
      prev_length += item.duration1;
    } else {
      if (prev_length >= filter_ticks) {
        if (prev_level) {
          temp.push_back(to_us(prev_length) * multiplier);
        } else {
          temp.push_back(-int32_t(to_us(prev_length)) * multiplier);
        }
      }
      prev_level = bool(item.level1);
      prev_length = item.duration1;
    }
    idle_level = !bool(item.level1);
  }
  if (prev_length >= filter_ticks && prev_level != idle_level) {
    if (prev_level) {
      temp.push_back(to_us(prev_length) * multiplier);
    } else {
      temp.push_back(-int32_t(to_us(prev_length)) * multiplier);
    }
  }
  if (!temp.empty()) {
    if (idle_level) {
      temp.push_back(IDLE_US * multiplier);
    } else {
      temp.push_back(-int32_t(IDLE_US) * multiplier);
    }
  }
  return temp;
}

// NEC address 0x04, command 0x08: leader, 32 bits, stop mark, then the end of the frame
std::vector<Symbol> nec() {
  std::vector<Symbol> items{sym(9000, true, 4500, false)};
  const uint32_t data = 0x04 | (0xFB << 8) | (0x08 << 16) | (0xF7u << 24);
  for (int bit = 0; bit < 32; bit++)
    items.push_back(sym(560, true, (data >> bit) & 1 ? 1690 : 560, false));
  items.push_back(sym(560, true, 0, false));
  return items;
}

// A long raw frame with varied lengths, some under the filter and some repeating the level
std::vector<Symbol> long_raw() {
  std::vector<Symbol> items;
  uint32_t seed = 12345;
  for (int i = 0; i < 120; i++) {
    seed = seed * 1103515245 + 12345;
    items.push_back(sym(20 + (seed >> 8) % 3000, (seed >> 4) & 1, 20 + (seed >> 16) % 3000, (seed >> 5) & 1));
  }
  return items;
}

// Odd length: the last symbol carries only its first half
std::vector<Symbol> odd_raw() {
  return {sym(300, true, 700, false), sym(1200, true, 400, false), sym(900, true, 0, false), sym(5, true, 5, false)};
}

using Frame = std::vector<Symbol> (*)();

}  // namespace

class RmtDecode : public ::testing::TestWithParam<std::tuple<Frame, uint32_t, int32_t>> {};

TEST_P(RmtDecode, MatchesTheOneByOneDecode) {
  const auto [frame, filter_ticks, multiplier] = GetParam();
  const std::vector<Symbol> items = frame();
  std::vector<int32_t> out(items.size() * 2 + 2);
  int32_t *end =
      decode_rmt_symbols(items.data(), items.size(), filter_ticks, TICKS_PER_TEN_US, multiplier, IDLE_US, out.data());
  out.resize(end - out.data());
  EXPECT_EQ(out, reference(items, filter_ticks, multiplier));
}

// Without a filter, with the default 50 µs one and a wide one; plain and inverted pins
INSTANTIATE_TEST_SUITE_P(Frames, RmtDecode,
                         ::testing::Combine(::testing::Values(Frame{nec}, Frame{long_raw}, Frame{odd_raw}),
                                            ::testing::Values(uint32_t{0}, uint32_t{50}, uint32_t{800}),
                                            ::testing::Values(int32_t{1}, int32_t{-1})));

}  // namespace esphome::remote_receiver::testing
