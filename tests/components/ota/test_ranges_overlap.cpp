// Pins the range test the ESP-IDF OTA backend uses to refuse an update slot that shares any byte with the
// running app, and a new partition table whose app partitions overlap each other.

#include <gtest/gtest.h>

#include "esphome/components/ota/ota_backend.h"

namespace esphome::ota::testing {

static constexpr uint32_t SLOT = 0x1C0000;

struct OverlapCase {
  uint32_t a_offset;
  uint32_t a_size;
  uint32_t b_offset;
  uint32_t b_size;
  bool expected;
};

class RangesOverlap : public ::testing::TestWithParam<OverlapCase> {};

TEST_P(RangesOverlap, MatchesExpected) {
  const auto &c = GetParam();
  EXPECT_EQ(ranges_overlap(c.a_offset, c.a_size, c.b_offset, c.b_size), c.expected);
  // The test is symmetric
  EXPECT_EQ(ranges_overlap(c.b_offset, c.b_size, c.a_offset, c.a_size), c.expected);
}

INSTANTIATE_TEST_SUITE_P(Cases, RangesOverlap,
                         ::testing::Values(
                             // Same start
                             OverlapCase{0x10000, SLOT, 0x10000, SLOT, true},
                             // Different start, partly overlapping (the case a start-address check misses)
                             OverlapCase{0x10000, SLOT, 0x100000, SLOT, true},
                             // One range inside the other
                             OverlapCase{0x10000, SLOT, 0x20000, 0x10000, true},
                             // Last byte of a is the first byte of b
                             OverlapCase{0x10000, 0x10001, 0x20000, 0x10000, true},
                             // Adjacent, a ends where b starts
                             OverlapCase{0x10000, SLOT, 0x10000 + SLOT, SLOT, false},
                             // Disjoint with a gap
                             OverlapCase{0x10000, 0x10000, 0x40000, 0x10000, false},
                             // The end of b wraps past 32 bits, so a 32-bit sum would miss the overlap
                             OverlapCase{0xFFFFF000, 0x800, 0xFFFFE000, 0x2000, true},
                             // The end of a runs past 32 bits; the range does not wrap round to address 0
                             OverlapCase{0xFFFFF000, 0x2000, 0x0, 0x800, false},
                             // An empty range shares no byte, at the same start or inside the other range
                             OverlapCase{0x10000, 0, 0x10000, SLOT, false},
                             OverlapCase{0x20000, 0, 0x10000, SLOT, false},
                             OverlapCase{0x10000, 0, 0x10000, 0, false}));

}  // namespace esphome::ota::testing
