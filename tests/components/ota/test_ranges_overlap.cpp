// ranges_overlap() guards the update slot and the new table's app partitions.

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
  EXPECT_EQ(ranges_overlap(c.b_offset, c.b_size, c.a_offset, c.a_size), c.expected);
}

INSTANTIATE_TEST_SUITE_P(Cases, RangesOverlap,
                         ::testing::Values(OverlapCase{0x10000, SLOT, 0x10000, SLOT, true},
                                           // Partial overlap, missed by a start-address check
                                           OverlapCase{0x10000, SLOT, 0x100000, SLOT, true},
                                           OverlapCase{0x10000, SLOT, 0x20000, 0x10000, true},
                                           // One shared byte
                                           OverlapCase{0x10000, 0x10001, 0x20000, 0x10000, true},
                                           // Adjacent
                                           OverlapCase{0x10000, SLOT, 0x10000 + SLOT, SLOT, false},
                                           OverlapCase{0x10000, 0x10000, 0x40000, 0x10000, false},
                                           // b's end wraps past 32 bits
                                           OverlapCase{0xFFFFF000, 0x800, 0xFFFFE000, 0x2000, true},
                                           // a's end runs past 32 bits, no wrap to address 0
                                           OverlapCase{0xFFFFF000, 0x2000, 0x0, 0x800, false},
                                           // Empty ranges
                                           OverlapCase{0x10000, 0, 0x10000, SLOT, false},
                                           OverlapCase{0x20000, 0, 0x10000, SLOT, false},
                                           OverlapCase{0x10000, 0, 0x10000, 0, false}));

}  // namespace esphome::ota::testing
