#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "esphome/components/sensor/filter.h"

namespace esphome::sensor::testing {

/// The results a filter sends for the values 1, 2, 3, ..., with the number of the value that each came at
struct Sent {
  int at;
  float value;
  bool operator==(const Sent &) const = default;
};
static std::vector<Sent> feed(Filter &filter, int count) {
  std::vector<Sent> sent;
  for (int i = 1; i <= count; i++) {
    if (const auto result = filter.new_value(i))
      sent.push_back({i, *result});
  }
  return sent;
}

TEST(SensorBatchFilter, FirstBatchEndsAtSendFirstAt) {
  StreamingMaxFilter max(4, 1);
  EXPECT_EQ(feed(max, 10), (std::vector<Sent>{{1, 1.0f}, {5, 5.0f}, {9, 9.0f}}));
  StreamingMinFilter min(4, 3);
  EXPECT_EQ(feed(min, 12), (std::vector<Sent>{{3, 1.0f}, {7, 4.0f}, {11, 8.0f}}));
  StreamingMovingAverageFilter average(4, 4);
  EXPECT_EQ(feed(average, 8), (std::vector<Sent>{{4, 2.5f}, {8, 6.5f}}));
}

TEST(SensorBatchFilter, WindowOfOneSendsEveryValue) {
  StreamingMinFilter min(1, 1);
  EXPECT_EQ(feed(min, 3), (std::vector<Sent>{{1, 1.0f}, {2, 2.0f}, {3, 3.0f}}));
}

// A batch without any value gives NaN and does not touch the next one
template<typename T> class SensorBatchNanTest : public ::testing::Test {};
using BatchFilters = ::testing::Types<StreamingMinFilter, StreamingMaxFilter, StreamingMovingAverageFilter>;
TYPED_TEST_SUITE(SensorBatchNanTest, BatchFilters);

TYPED_TEST(SensorBatchNanTest, NanValuesAreSkipped) {
  TypeParam filter(2, 2);
  EXPECT_FALSE(filter.new_value(NAN).has_value());
  EXPECT_TRUE(std::isnan(filter.new_value(NAN).value_or(0.0f)));
  EXPECT_FALSE(filter.new_value(NAN).has_value());
  EXPECT_EQ(filter.new_value(7.0f), optional<float>(7.0f));
  EXPECT_FALSE(filter.new_value(3.0f).has_value());
  EXPECT_EQ(filter.new_value(3.0f), optional<float>(3.0f));
}

TEST(SensorExponentialMovingAverage, StartsAtTheFirstValueThatIsNotNan) {
  ExponentialMovingAverageFilter filter(0.5f, 1, 1);
  EXPECT_TRUE(std::isnan(filter.new_value(NAN).value_or(0.0f)));
  EXPECT_EQ(filter.new_value(10.0f), optional<float>(10.0f));
  EXPECT_TRUE(std::isnan(filter.new_value(NAN).value_or(0.0f)));
  EXPECT_EQ(filter.new_value(20.0f), optional<float>(15.0f));
}

// Infinities of both signs make the average NaN, which must not last
TEST(SensorExponentialMovingAverage, StartsAgainAfterTheAverageBecameNan) {
  ExponentialMovingAverageFilter filter(0.5f, 1, 1);
  filter.new_value(INFINITY);
  EXPECT_TRUE(std::isnan(filter.new_value(-INFINITY).value_or(0.0f)));
  EXPECT_EQ(filter.new_value(10.0f), optional<float>(10.0f));
  EXPECT_EQ(filter.new_value(20.0f), optional<float>(15.0f));
}

}  // namespace esphome::sensor::testing
