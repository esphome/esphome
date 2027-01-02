#include <gtest/gtest.h>

#include <algorithm>

#include "esphome/components/light/color_mode.h"
#include "esphome/components/light/light_color_values.h"

namespace esphome::light::testing {

namespace {

LightColorValues cwww(float cold_white, float warm_white) {
  LightColorValues v;
  v.set_color_mode(ColorMode::COLD_WARM_WHITE);
  v.set_state(true);
  v.set_brightness(1.0f);
  v.set_cold_white(cold_white);
  v.set_warm_white(warm_white);
  return v;
}

}  // namespace

// https://github.com/esphome/esphome/issues/24629
TEST(LightColorValuesLerp, ColdToWarmKeepsTheBrighterChannelAtFullLevel) {
  const auto start = cwww(1.0f, 0.0f);
  const auto end = cwww(0.0f, 1.0f);
  for (float p : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
    const auto v = LightColorValues::lerp(start, end, p);
    EXPECT_FLOAT_EQ(std::max(v.get_cold_white(), v.get_warm_white()), 1.0f) << "at " << p;
  }
  const auto middle = LightColorValues::lerp(start, end, 0.5f);
  EXPECT_FLOAT_EQ(middle.get_cold_white(), middle.get_warm_white());
}

TEST(LightColorValuesLerp, ColdWarmLevelChangesLinearly) {
  const auto v = LightColorValues::lerp(cwww(0.8f, 0.0f), cwww(0.0f, 0.4f), 0.5f);
  EXPECT_FLOAT_EQ(std::max(v.get_cold_white(), v.get_warm_white()), 0.6f);
}

TEST(LightColorValuesLerp, ColdWarmFadeToZeroStaysFinite) {
  const auto start = cwww(1.0f, 0.5f);
  const auto end = cwww(0.0f, 0.0f);
  const auto middle = LightColorValues::lerp(start, end, 0.5f);
  EXPECT_FLOAT_EQ(middle.get_cold_white(), 0.5f);
  EXPECT_FLOAT_EQ(middle.get_warm_white(), 0.25f);
  const auto last = LightColorValues::lerp(start, end, 1.0f);
  EXPECT_FLOAT_EQ(last.get_cold_white(), 0.0f);
  EXPECT_FLOAT_EQ(last.get_warm_white(), 0.0f);
}

}  // namespace esphome::light::testing
