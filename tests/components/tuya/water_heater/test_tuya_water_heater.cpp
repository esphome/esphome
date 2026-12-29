#include <gtest/gtest.h>

#include <cstdint>

#include "esphome/components/tuya/water_heater/tuya_water_heater.h"
#include "../common.h"

namespace esphome::tuya::testing {

namespace {

constexpr uint8_t TARGET_DP = 3;

class TuyaWaterHeaterTargetTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->heater_.set_tuya_parent(&this->tuya_);
    this->heater_.set_target_temperature_id(TARGET_DP);
    this->heater_.set_visual_min_temperature_override(30.0f);
    this->heater_.set_visual_max_temperature_override(75.0f);
  }

  uint32_t send_target_(float target) {
    this->tuya_.integer_writes.clear();
    this->heater_.make_call().set_target_temperature(target).perform();
    auto &writes = this->tuya_.integer_writes[TARGET_DP];
    EXPECT_EQ(writes.size(), 1u);
    return writes.empty() ? 0 : writes.back();
  }

  FakeTuya tuya_;
  TuyaWaterHeater heater_;
};

}  // namespace

// 50.1 / 0.1 is just under 501 in float; it must still be sent as 501, not 500 (50.0 °C).
TEST_F(TuyaWaterHeaterTargetTest, TenthMultiplierSendsNearestValue) {
  this->heater_.set_target_temperature_multiplier(0.1f);
  EXPECT_EQ(this->send_target_(50.1f), 501u);
  EXPECT_EQ(this->send_target_(50.6f), 506u);
}

}  // namespace esphome::tuya::testing
