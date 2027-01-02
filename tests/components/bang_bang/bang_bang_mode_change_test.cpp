#include <gtest/gtest.h>

#include "esphome/components/bang_bang/bang_bang_climate.h"
#include "esphome/components/climate/climate.h"

namespace esphome::bang_bang::testing {

class BangBangModeChangeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->climate_.set_supports_heat(true);
    this->climate_.set_supports_cool(true);
    this->climate_.set_normal_config(BangBangClimateTargetTempConfig(20.0f, 24.0f));
    this->climate_.target_temperature_low = 20.0f;
    this->climate_.target_temperature_high = 24.0f;
  }

  void set_mode_(climate::ClimateMode mode) {
    auto call = this->climate_.make_call();
    call.set_mode(mode);
    call.perform();
  }

  BangBangClimate climate_;
};

TEST_F(BangBangModeChangeTest, SwitchingFromHeatToCoolStopsHeating) {
  this->climate_.current_temperature = 18.0f;
  this->set_mode_(climate::CLIMATE_MODE_HEAT);
  ASSERT_EQ(this->climate_.action, climate::CLIMATE_ACTION_HEATING);

  // The room warms into the 20-24 range; HEAT keeps heating up to the high set point.
  this->climate_.current_temperature = 21.0f;
  this->set_mode_(climate::CLIMATE_MODE_HEAT);
  ASSERT_EQ(this->climate_.action, climate::CLIMATE_ACTION_HEATING);

  // COOL never heats, so the heater must go off right away.
  this->set_mode_(climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_IDLE);
}

TEST_F(BangBangModeChangeTest, SwitchingFromCoolToHeatStopsCooling) {
  this->climate_.current_temperature = 26.0f;
  this->set_mode_(climate::CLIMATE_MODE_COOL);
  ASSERT_EQ(this->climate_.action, climate::CLIMATE_ACTION_COOLING);

  this->climate_.current_temperature = 23.0f;
  this->set_mode_(climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_IDLE);
}

TEST_F(BangBangModeChangeTest, HeatStillRunsUpToTheHighSetPoint) {
  this->climate_.current_temperature = 18.0f;
  this->set_mode_(climate::CLIMATE_MODE_HEAT);
  ASSERT_EQ(this->climate_.action, climate::CLIMATE_ACTION_HEATING);

  // In range: HEAT keeps heating (hysteresis) until the high set point is passed.
  this->climate_.current_temperature = 23.0f;
  this->set_mode_(climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_HEATING);

  this->climate_.current_temperature = 24.5f;
  this->set_mode_(climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_IDLE);
}

}  // namespace esphome::bang_bang::testing
