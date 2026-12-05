#include <gtest/gtest.h>
#include <cstdint>
#include <cstdlib>

#include "esphome/components/fusb302b/pd.h"

namespace esphome::fusb302b::testing {

// The comparator of the chip: code 0 compares with 420 mV, and each code adds another 420 mV
static bool vbus_is_above(int vbus_mv, uint8_t code) { return vbus_mv > (code + 1) * 420; }

// Runs the search to the end and returns the number of comparisons. Stops after 8 so that a broken search cannot hang.
static int run_search(VbusVoltageSearch &search, int vbus_mv) {
  int comparisons = 0;
  while (!search.done() && comparisons < 8) {
    const uint8_t code = search.next_code();
    EXPECT_LE(code, 63) << "VBUS " << vbus_mv << " mV";
    search.advance(vbus_is_above(vbus_mv, code));
    comparisons++;
  }
  return comparisons;
}

// Above 420 mV the result is the middle of a 420 mV step, so it is at most 210 mV off. Up to 420 mV (below the first
// threshold) the result is 0, and above 26880 mV (the last threshold) it is UINT16_MAX.
TEST(FUSB302BVbusVoltage, WholeRangeIsWithinHalfAStepInAtMostSevenComparisons) {
  for (int vbus_mv = 0; vbus_mv <= 28000; vbus_mv++) {
    SCOPED_TRACE(vbus_mv);
    VbusVoltageSearch search;
    ASSERT_LE(run_search(search, vbus_mv), 7);
    ASSERT_TRUE(search.done());
    if (vbus_mv <= 420) {
      ASSERT_EQ(search.result_mv(), 0);
    } else if (vbus_mv > 26880) {
      ASSERT_EQ(search.result_mv(), UINT16_MAX);
    } else {
      ASSERT_LE(std::abs(search.result_mv() - vbus_mv), 210);
    }
  }
}

TEST(FUSB302BVbusVoltage, KnownVoltages) {
  struct Case {
    int vbus_mv;
    uint16_t expected_mv;
  };
  static constexpr Case CASES[] = {
      // The usual supply voltages
      {5000, 4830},
      {9000, 9030},
      {12000, 11970},
      {15000, 14910},
      {20000, 19950},
      // Both ends of the range
      {0, 0},
      {420, 0},
      {421, 630},
      {26880, 26670},
      {26881, UINT16_MAX},
      // Code 11 compares with 5040 mV. A voltage equal to the threshold is not above it.
      {5040, 4830},
      {5041, 5250},
  };
  for (const Case &c : CASES) {
    SCOPED_TRACE(c.vbus_mv);
    VbusVoltageSearch search;
    run_search(search, c.vbus_mv);
    EXPECT_TRUE(search.done());
    EXPECT_EQ(search.result_mv(), c.expected_mv);
  }
}

TEST(FUSB302BVbusVoltage, ResetInTheMiddleOfASearch) {
  VbusVoltageSearch search;
  const uint8_t first_code = search.next_code();
  for (int i = 0; i < 3; i++)
    search.advance(vbus_is_above(20000, search.next_code()));
  ASSERT_FALSE(search.done());

  search = {};
  EXPECT_FALSE(search.done());
  EXPECT_EQ(search.next_code(), first_code);
  EXPECT_LE(run_search(search, 5000), 7);
  EXPECT_TRUE(search.done());
  EXPECT_EQ(search.result_mv(), 4830);
}

}  // namespace esphome::fusb302b::testing
