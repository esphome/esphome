#include <gtest/gtest.h>
#include <cmath>
#include <vector>

#include "esphome/components/adc/adc_sensor.h"

namespace esphome::adc {

// The ADC sensor has no host platform: these stand-ins let the class link.
void ADCSensor::setup() {}
void ADCSensor::dump_config() {}
float ADCSensor::sample() { return 0.0f; }

}  // namespace esphome::adc

namespace esphome::adc::testing {

struct AggregatorCase {
  const char *name;
  SamplingMode mode;
  std::vector<uint32_t> samples;
  float expected;
};

class AggregatorTest : public ::testing::TestWithParam<AggregatorCase> {};

TEST_P(AggregatorTest, Aggregates) {
  const auto &c = GetParam();
  Aggregator<uint32_t> aggr(c.mode);
  for (uint32_t sample : c.samples)
    aggr.add_sample(sample);
  EXPECT_EQ(aggr.aggregate(), c.expected);  // exact: an average one ULP above every reading must fail
}

INSTANTIATE_TEST_SUITE_P(
    ADC, AggregatorTest,
    ::testing::Values(
        AggregatorCase{"AverageKeepsHalf", SamplingMode::AVG, {100, 101}, 100.5f},
        AggregatorCase{"AverageKeepsThird", SamplingMode::AVG, {100, 100, 101}, 100.0f + 1.0f / 3.0f},
        AggregatorCase{"AverageOfMaxSamples", SamplingMode::AVG, std::vector<uint32_t>(255, 4095), 4095.0f},
        // ESP32-S31: the 17-bit sum is past 2^24, which a float cannot hold exactly
        AggregatorCase{"AverageOf17BitSamples", SamplingMode::AVG, std::vector<uint32_t>(129, 131071), 131071.0f},
        AggregatorCase{"Minimum", SamplingMode::MIN, {7, 3, 9}, 3.0f},
        AggregatorCase{"Maximum", SamplingMode::MAX, {7, 3, 9}, 9.0f}),
    [](const ::testing::TestParamInfo<AggregatorCase> &info) { return info.param.name; });

class AggregatorEmptyTest : public ::testing::TestWithParam<SamplingMode> {};

// No sample at all, as when every read fails, must not look like a reading
TEST_P(AggregatorEmptyTest, IsNan) {
  Aggregator<uint32_t> aggr(GetParam());
  EXPECT_TRUE(std::isnan(aggr.aggregate()));
}

INSTANTIATE_TEST_SUITE_P(ADC, AggregatorEmptyTest,
                         ::testing::Values(SamplingMode::AVG, SamplingMode::MIN, SamplingMode::MAX));

}  // namespace esphome::adc::testing
