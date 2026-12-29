#include <gtest/gtest.h>

#include "esphome/components/bang_bang/bang_bang_climate.h"
#include "esphome/components/climate/climate.h"

namespace esphome::bang_bang::testing {

class BangBangPresetTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->climate_.set_supports_heat(true);
    this->climate_.set_supports_cool(true);
    this->climate_.set_normal_config(BangBangClimateTargetTempConfig(20.0f, 24.0f));
    this->climate_.set_away_config(BangBangClimateTargetTempConfig(15.0f, 28.0f));
    this->climate_.current_temperature = 22.0f;
  }

  BangBangClimate climate_;
};

TEST_F(BangBangPresetTest, RestoreKeepsTheSavedSetPoints) {
  // The state saved before a reboot: set points the user changed, with the home preset active.
  // setup() turns this into a call with the mode, both set points and the preset.
  climate::ClimateDeviceRestoreState saved{};
  saved.mode = climate::CLIMATE_MODE_HEAT_COOL;
  saved.target_temperature_low = 18.5f;
  saved.target_temperature_high = 25.5f;
  saved.preset = climate::CLIMATE_PRESET_HOME;
  saved.to_call(&this->climate_).perform();

  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_HOME);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature_low, 18.5f);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature_high, 25.5f);
}

TEST_F(BangBangPresetTest, RestoreKeepsTheSavedSetPointsInAway) {
  climate::ClimateDeviceRestoreState saved{};
  saved.mode = climate::CLIMATE_MODE_HEAT_COOL;
  saved.target_temperature_low = 16.0f;
  saved.target_temperature_high = 27.0f;
  saved.preset = climate::CLIMATE_PRESET_AWAY;
  saved.to_call(&this->climate_).perform();

  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_AWAY);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature_low, 16.0f);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature_high, 27.0f);
}

TEST_F(BangBangPresetTest, PresetOnlyStillLoadsThePresetDefaults) {
  auto call = this->climate_.make_call();
  call.set_mode(climate::CLIMATE_MODE_HEAT_COOL);
  call.set_target_temperature_low(18.5f);
  call.set_target_temperature_high(25.5f);
  call.perform();

  auto away = this->climate_.make_call();
  away.set_preset(climate::CLIMATE_PRESET_AWAY);
  away.perform();

  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_AWAY);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature_low, 15.0f);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature_high, 28.0f);
}

}  // namespace esphome::bang_bang::testing
