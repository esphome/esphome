#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

#include "esphome/components/sensor/filter.h"

namespace esphome::sensor::testing {

static constexpr uint16_t WINDOW_SIZE = 9;

/// The values the filter has to pick from: the last window_size ones without NaN, sorted
static std::vector<float> sorted_window(const std::vector<float> &values, size_t end) {
  std::vector<float> window;
  for (size_t i = end > WINDOW_SIZE ? end - WINDOW_SIZE : 0; i < end; i++) {
    if (!std::isnan(values[i]))
      window.push_back(values[i]);
  }
  std::sort(window.begin(), window.end());
  return window;
}

/// Repeated values, NaN of both signs, infinities, zeros of both signs, the smallest and the largest floats
static std::vector<float> test_values() {
  static constexpr float SPECIAL[] = {NAN,
                                      -NAN,
                                      INFINITY,
                                      -INFINITY,
                                      0.0f,
                                      -0.0f,
                                      std::numeric_limits<float>::max(),
                                      std::numeric_limits<float>::lowest(),
                                      std::numeric_limits<float>::denorm_min(),
                                      -std::numeric_limits<float>::denorm_min()};
  std::mt19937 rng(1);
  std::vector<float> values;
  for (int i = 0; i < 5000; i++) {
    const uint32_t kind = rng() % 20;
    if (kind < std::size(SPECIAL)) {
      values.push_back(SPECIAL[kind]);
    } else if (kind < 15) {
      values.push_back(static_cast<float>(rng() % 5) - 2.0f);
    } else {
      values.push_back((static_cast<float>(rng() % 200000) - 100000.0f) / 137.0f);
    }
  }
  values.insert(values.end(), WINDOW_SIZE, NAN);  // ends with a window without any value
  return values;
}

static void expect_same(float expected, float actual, size_t end) {
  if (std::isnan(expected)) {
    EXPECT_TRUE(std::isnan(actual)) << "after " << end << " values";
  } else {
    EXPECT_EQ(expected, actual) << "after " << end << " values";
  }
}

TEST(SensorSortedWindowFilter, MedianMatchesASortedWindow) {
  MedianFilter filter(WINDOW_SIZE, 1, 1);
  const std::vector<float> values = test_values();
  for (size_t end = 1; end <= values.size(); end++) {
    const std::vector<float> window = sorted_window(values, end);
    const size_t count = window.size();
    float expected = NAN;
    if (count != 0)
      expected = count % 2 ? window[count / 2] : (window[count / 2 - 1] + window[count / 2]) / 2.0f;
    expect_same(expected, *filter.new_value(values[end - 1]), end);
  }
}

class SensorQuantileFilter : public ::testing::TestWithParam<float> {};

TEST_P(SensorQuantileFilter, MatchesASortedWindow) {
  QuantileFilter filter(WINDOW_SIZE, 1, 1, GetParam());
  const std::vector<float> values = test_values();
  for (size_t end = 1; end <= values.size(); end++) {
    const std::vector<float> window = sorted_window(values, end);
    const float expected = window.empty() ? NAN : window[static_cast<size_t>(ceilf(window.size() * GetParam())) - 1];
    expect_same(expected, *filter.new_value(values[end - 1]), end);
  }
}

INSTANTIATE_TEST_SUITE_P(Quantiles, SensorQuantileFilter, ::testing::Values(0.01f, 0.25f, 0.5f, 0.9f, 1.0f));

}  // namespace esphome::sensor::testing
