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

constexpr uint32_t TICKS_PER_TEN_US = 10;  // 1 MHz: one tick per µs
constexpr int32_t IDLE_US = 10000;

Symbol sym(uint16_t d0, bool l0, uint16_t d1, bool l1) {
  Symbol s{};
  s.duration0 = d0;
  s.level0 = l0;
  s.duration1 = d1;
  s.level1 = l1;
  return s;
}

std::vector<int32_t> decode(const std::vector<Symbol> &items, uint32_t filter_ticks, bool inverted,
                            uint32_t ticks_per_ten_us = TICKS_PER_TEN_US) {
  std::vector<int32_t> out(items.size() * 2 + 2);
  const int32_t *end = decode_rmt_symbols(items.data(), items.size(), filter_ticks, ticks_per_ten_us, inverted,
                                          static_cast<uint32_t>(IDLE_US), out.data());
  out.resize(end - out.data());
  return out;
}

// An inverted pin flips every sign
std::vector<int32_t> signed_for(std::vector<int32_t> pulses, bool inverted) {
  for (int32_t &pulse : pulses)
    pulse *= 1 - 2 * int32_t{inverted};
  return pulses;
}

// NEC address 0x04, command 0x08: leader, 32 bits, stop mark, then the end of the frame
constexpr uint32_t NEC_DATA = 0x04 | (0xFB << 8) | (0x08 << 16) | (0xF7u << 24);

// `ticks_per_us` scales the durations to the RMT clock: 1 at 1 MHz, 2 at 2 MHz
std::vector<Symbol> nec(uint16_t ticks_per_us = 1) {
  std::vector<Symbol> items{sym(9000 * ticks_per_us, true, 4500 * ticks_per_us, false)};
  for (uint32_t bit = 0; bit < 32; bit++)
    items.push_back(sym(560 * ticks_per_us, true, (560 + 1130 * ((NEC_DATA >> bit) & 1)) * ticks_per_us, false));
  items.push_back(sym(560 * ticks_per_us, true, 0, false));
  return items;
}

std::vector<int32_t> nec_pulses() {
  std::vector<int32_t> pulses{9000, -4500};
  for (uint32_t bit = 0; bit < 32; bit++) {
    pulses.push_back(560);
    pulses.push_back(-int32_t(560 + 1130 * ((NEC_DATA >> bit) & 1)));
  }
  pulses.push_back(560);
  pulses.push_back(-IDLE_US);
  return pulses;
}

// Odd length: the third symbol carries only its first half, and garbage follows
const std::vector<Symbol> ODD_RAW{sym(300, true, 700, false), sym(1200, true, 400, false), sym(900, true, 0, false),
                                  sym(5, true, 5, false)};

// Even length: a symbol whose first half is zero ends the frame, and its second half is garbage too
const std::vector<Symbol> EVEN_RAW{sym(300, true, 700, false), sym(0, true, 5, false), sym(5, true, 5, false)};

}  // namespace

struct FrameCase {
  std::vector<Symbol> items;
  uint32_t filter_ticks;
  std::vector<int32_t> pulses;  // for a plain pin
};

class RmtDecode : public ::testing::TestWithParam<std::tuple<FrameCase, bool>> {};

TEST_P(RmtDecode, GivesThePulses) {
  const auto &[frame, inverted] = GetParam();
  EXPECT_EQ(decode(frame.items, frame.filter_ticks, inverted), signed_for(frame.pulses, inverted));
}

// With no filter the first pulse is an empty space: the decoder starts on a 0 µs space, which passes a 0 filter.
// A 500 µs filter folds the short pulses of the odd frame into their neighbours.
INSTANTIATE_TEST_SUITE_P(
    Frames, RmtDecode,
    ::testing::Combine(::testing::Values(FrameCase{nec(), 50, nec_pulses()},
                                         FrameCase{ODD_RAW, 0, {0, 300, -700, 1200, -400, 900, -IDLE_US}},
                                         FrameCase{ODD_RAW, 500, {-1000, 2500, -IDLE_US}},
                                         FrameCase{EVEN_RAW, 0, {0, 300, -700, IDLE_US}}),
                       ::testing::Bool()));

// A long frame of strictly alternating marks and spaces with no filter: every half is its own pulse
TEST(RmtDecodeLong, EveryHalfIsAPulse) {
  std::vector<Symbol> items;
  std::vector<int32_t> pulses{0};
  uint32_t seed = 12345;
  for (int i = 0; i < 120; i++) {
    seed = seed * 1103515245 + 12345;
    const uint16_t mark = 1 + (seed >> 8) % 30000;
    const uint16_t space = 1 + (seed >> 16) % 30000;
    items.push_back(sym(mark, true, space, false));
    pulses.push_back(mark);
    pulses.push_back(-space);
  }
  // Ends on a space, so the idle is a mark
  pulses.push_back(IDLE_US);
  EXPECT_EQ(decode(items, 0, false), pulses);
}

// The same NEC frame at a 2 MHz RMT clock: ticks are converted back to the same µs
TEST(RmtDecodeClock, TwoMegahertzGivesTheSamePulses) { EXPECT_EQ(decode(nec(2), 100, false, 20), nec_pulses()); }

}  // namespace esphome::remote_receiver::testing
