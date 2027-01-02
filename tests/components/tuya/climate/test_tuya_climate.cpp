#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/tuya/climate/tuya_climate.h"
#include "../common.h"

namespace esphome::tuya::testing {

namespace {

constexpr uint8_t TARGET_DP = 2;

class TuyaClimateTargetTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->climate_.set_tuya_parent(&this->tuya_);
    this->climate_.set_supports_heat(true);
    this->climate_.set_supports_cool(false);
    this->climate_.set_target_temperature_id(TARGET_DP);
  }

  uint32_t send_target_(float target) {
    this->tuya_.integer_writes.clear();
    this->climate_.make_call().set_target_temperature(target).perform();
    auto &writes = this->tuya_.integer_writes[TARGET_DP];
    EXPECT_EQ(writes.size(), 1u);
    return writes.empty() ? 0 : writes.back();
  }

  FakeTuya tuya_;
  TuyaClimate climate_;
};

}  // namespace

// 21.3 / 0.1 is 212.99998 in float; it must still be sent as 213, not 212 (21.2 °C).
TEST_F(TuyaClimateTargetTest, TenthMultiplierSendsNearestValue) {
  this->climate_.set_target_temperature_multiplier(0.1f);
  EXPECT_EQ(this->send_target_(21.3f), 213u);
  EXPECT_EQ(this->send_target_(16.8f), 168u);
  EXPECT_EQ(this->send_target_(25.3f), 253u);
  EXPECT_EQ(this->send_target_(21.5f), 215u);
}

TEST_F(TuyaClimateTargetTest, HalfMultiplierSendsNearestValue) {
  this->climate_.set_target_temperature_multiplier(0.5f);
  EXPECT_EQ(this->send_target_(21.5f), 43u);
  EXPECT_EQ(this->send_target_(22.0f), 44u);
}

}  // namespace esphome::tuya::testing
