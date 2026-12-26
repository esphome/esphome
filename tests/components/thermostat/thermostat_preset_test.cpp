#include <gtest/gtest.h>

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/thermostat/thermostat_climate.h"
#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/hal.h"

namespace esphome::thermostat::testing {

// The "None" preset heats to 20 degrees, like the configuration in issue #23561.
static const ThermostatPresetEntry PRESETS[] = {
    {climate::CLIMATE_PRESET_NONE, ThermostatClimateTargetTempConfig(20.0f)},
    {climate::CLIMATE_PRESET_AWAY, ThermostatClimateTargetTempConfig(12.0f)},
};

static const ThermostatCustomPresetEntry CUSTOM_PRESETS[] = {
    {"Warm", ThermostatClimateTargetTempConfig(22.0f)},
};

class ThermostatPresetTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->thermostat_.set_sensor(&this->sensor_);
    this->thermostat_.set_supports_heat(true);
    this->thermostat_.set_heat_deadband(0.3f);
    this->thermostat_.set_heat_overrun(0.1f);
    this->thermostat_.set_heating_minimum_run_time_in_sec(600);
    this->thermostat_.set_heating_minimum_off_time_in_sec(0);
    this->thermostat_.set_idle_minimum_time_in_sec(0);
    this->thermostat_.set_use_startup_delay(false);
    this->thermostat_.set_on_boot_restore_from(OnBootRestoreFrom::DEFAULT_PRESET);
    this->thermostat_.set_preset_config(PRESETS, sizeof(PRESETS) / sizeof(PRESETS[0]));
    this->thermostat_.set_custom_preset_config(CUSTOM_PRESETS, sizeof(CUSTOM_PRESETS) / sizeof(CUSTOM_PRESETS[0]));
    this->thermostat_.set_supported_custom_presets({"Warm"});
    this->thermostat_.set_default_preset(climate::CLIMATE_PRESET_AWAY);
    this->sensor_.state = 15.4f;
    this->thermostat_.setup();
    this->thermostat_.mode = climate::CLIMATE_MODE_HEAT;
    this->thermostat_.refresh();
    // Expire the idle timer (the setters clamp zero to one second) so that heating is allowed to start.
    // loop() reads the time from App, so move it one second past the timer's start.
    {
      LoopBlockingGuard guard{nullptr, nullptr, millis() + 1000};
      this->thermostat_.loop();
    }
    ASSERT_EQ(this->thermostat_.action, climate::CLIMATE_ACTION_IDLE);
  }

  sensor::Sensor sensor_;
  ThermostatClimate thermostat_;
};

TEST_F(ThermostatPresetTest, PresetAndTargetInOneCallUsesTheCallTarget) {
  // A call that sets a preset and a target temperature together: the call's target replaces the
  // preset's default, so the result must be the same as if only 14.5 had been requested.
  auto call = this->thermostat_.make_call();
  call.set_preset(climate::CLIMATE_PRESET_NONE);
  call.set_target_temperature(14.5f);
  call.perform();

  EXPECT_FLOAT_EQ(this->thermostat_.target_temperature, 14.5f);
  EXPECT_EQ(this->thermostat_.preset, climate::CLIMATE_PRESET_NONE);
  // 15.4 is above 14.5, so the heater must not have been switched on. Before the fix the preset's
  // 20 degrees was acted on first and the minimum run time then kept the heater on.
  EXPECT_EQ(this->thermostat_.action, climate::CLIMATE_ACTION_IDLE);
}

TEST_F(ThermostatPresetTest, CustomPresetAndTargetInOneCallUsesTheCallTarget) {
  auto call = this->thermostat_.make_call();
  call.set_preset("Warm");
  call.set_target_temperature(14.5f);
  call.perform();

  EXPECT_FLOAT_EQ(this->thermostat_.target_temperature, 14.5f);
  EXPECT_TRUE(this->thermostat_.has_custom_preset());
  EXPECT_EQ(this->thermostat_.action, climate::CLIMATE_ACTION_IDLE);
}

TEST_F(ThermostatPresetTest, DefaultPresetIsAppliedAtSetup) {
  EXPECT_FLOAT_EQ(this->thermostat_.target_temperature, 12.0f);
  EXPECT_EQ(this->thermostat_.preset, climate::CLIMATE_PRESET_AWAY);
}

TEST_F(ThermostatPresetTest, PresetOnlyStillActsOnThePresetTarget) {
  auto call = this->thermostat_.make_call();
  call.set_preset(climate::CLIMATE_PRESET_NONE);
  call.perform();

  EXPECT_FLOAT_EQ(this->thermostat_.target_temperature, 20.0f);
  EXPECT_EQ(this->thermostat_.action, climate::CLIMATE_ACTION_HEATING);
}

// The default preset sets the mode, fan mode and swing mode as well. setup() must act on all of
// them right away, without waiting for a later refresh().
static const ThermostatPresetEntry STARTUP_PRESETS[] = {
    {climate::CLIMATE_PRESET_AWAY,
     ThermostatClimateTargetTempConfig(12.0f, NAN, NAN, climate::CLIMATE_MODE_HEAT, climate::CLIMATE_FAN_LOW,
                                       climate::CLIMATE_SWING_VERTICAL)},
};

static const ThermostatCustomPresetEntry STARTUP_CUSTOM_PRESETS[] = {
    {"Warm", ThermostatClimateTargetTempConfig(22.0f, NAN, NAN, climate::CLIMATE_MODE_HEAT, climate::CLIMATE_FAN_LOW,
                                               climate::CLIMATE_SWING_VERTICAL)},
};

// How often each startup automation ran; reset by ThermostatStartupTest::SetUp().
static int heat_mode_count;            // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static int fan_mode_low_count;         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static int swing_mode_vertical_count;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static int temperature_change_count;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void count_heat_mode() { heat_mode_count++; }
static void count_fan_mode_low() { fan_mode_low_count++; }
static void count_swing_mode_vertical() { swing_mode_vertical_count++; }
static void count_temperature_change() { temperature_change_count++; }

class ThermostatStartupTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->thermostat_.set_sensor(&this->sensor_);
    this->thermostat_.set_supports_heat(true);
    this->thermostat_.set_supports_fan_mode_low(true);
    this->thermostat_.set_supports_swing_mode_vertical(true);
    this->thermostat_.set_heat_deadband(0.3f);
    this->thermostat_.set_heat_overrun(0.1f);
    this->thermostat_.set_use_startup_delay(false);
    this->thermostat_.set_on_boot_restore_from(OnBootRestoreFrom::DEFAULT_PRESET);
    this->thermostat_.set_preset_config(STARTUP_PRESETS, sizeof(STARTUP_PRESETS) / sizeof(STARTUP_PRESETS[0]));
    this->thermostat_.set_custom_preset_config(STARTUP_CUSTOM_PRESETS,
                                               sizeof(STARTUP_CUSTOM_PRESETS) / sizeof(STARTUP_CUSTOM_PRESETS[0]));
    this->thermostat_.set_supported_custom_presets({"Warm"});
    heat_mode_count = 0;
    fan_mode_low_count = 0;
    swing_mode_vertical_count = 0;
    temperature_change_count = 0;
    this->thermostat_.set_heat_mode_trigger(TriggerTarget<>(trigger_target_call<count_heat_mode>));
    this->thermostat_.set_fan_mode_low_trigger(TriggerTarget<>(trigger_target_call<count_fan_mode_low>));
    this->thermostat_.set_swing_mode_vertical_trigger(TriggerTarget<>(trigger_target_call<count_swing_mode_vertical>));
    this->thermostat_.set_on_temperature_change(count_temperature_change);
    this->sensor_.state = 15.4f;
  }

  void expect_default_preset_acted_on_(float target) {
    EXPECT_FLOAT_EQ(this->thermostat_.target_temperature, target);
    EXPECT_EQ(this->thermostat_.mode, climate::CLIMATE_MODE_HEAT);
    EXPECT_EQ(heat_mode_count, 1);
    EXPECT_EQ(fan_mode_low_count, 1);
    EXPECT_EQ(swing_mode_vertical_count, 1);
    EXPECT_EQ(temperature_change_count, 1);
  }

  sensor::Sensor sensor_;
  ThermostatClimate thermostat_;
};

TEST_F(ThermostatStartupTest, DefaultPresetIsActedOnAtSetup) {
  this->thermostat_.set_default_preset(climate::CLIMATE_PRESET_AWAY);
  this->thermostat_.setup();

  EXPECT_EQ(this->thermostat_.preset, climate::CLIMATE_PRESET_AWAY);
  this->expect_default_preset_acted_on_(12.0f);
}

TEST_F(ThermostatStartupTest, DefaultCustomPresetIsActedOnAtSetup) {
  this->thermostat_.set_default_preset("Warm");
  this->thermostat_.setup();

  EXPECT_TRUE(this->thermostat_.has_custom_preset());
  this->expect_default_preset_acted_on_(22.0f);
}

}  // namespace esphome::thermostat::testing
