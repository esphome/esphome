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

static uint16_t measure(int vbus_mv) {
  VbusVoltageSearch search;
  run_search(search, vbus_mv);
  EXPECT_TRUE(search.done()) << "VBUS " << vbus_mv << " mV";
  return search.result_mv();
}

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

TEST(FUSB302BVbusVoltage, UsualSupplyVoltages) {
  EXPECT_EQ(measure(5000), 4830);
  EXPECT_EQ(measure(9000), 9030);
  EXPECT_EQ(measure(12000), 11970);
  EXPECT_EQ(measure(15000), 14910);
  EXPECT_EQ(measure(20000), 19950);
}

TEST(FUSB302BVbusVoltage, EndsOfTheRange) {
  EXPECT_EQ(measure(0), 0);
  EXPECT_EQ(measure(420), 0);
  EXPECT_EQ(measure(421), 630);
  EXPECT_EQ(measure(26880), 26670);
  EXPECT_EQ(measure(26881), UINT16_MAX);
}

TEST(FUSB302BVbusVoltage, BothSidesOfAThreshold) {
  // Code 11 compares with 5040 mV. A voltage equal to the threshold is not above it.
  EXPECT_EQ(measure(5040), 4830);
  EXPECT_EQ(measure(5041), 5250);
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
