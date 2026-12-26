#include <gtest/gtest.h>

#include "esphome/components/daikin_madoka/daikin_madoka_setpoint.h"

namespace esphome::daikin_madoka::testing {

class RangeClimate : public climate::Climate {
 public:
  explicit RangeClimate(float heat = 21, float cool = 22) {
    this->target_temperature_low = heat;
    this->target_temperature_high = cool;
    this->add_on_control_callback([this](climate::ClimateCall &call) {
      this->range_result =
          SetpointConfig::normalize_range(call, this->target_temperature_low, this->target_temperature_high);
      this->has_targets = call.get_target_temperature_low() || call.get_target_temperature_high();
    });
  }

  climate::ClimateTraits traits() override {
    climate::ClimateTraits result;
    result.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_HEAT,
                                climate::CLIMATE_MODE_COOL});
    result.set_supported_fan_modes({climate::CLIMATE_FAN_LOW});
    result.add_feature_flags(climate::CLIMATE_SUPPORTS_TWO_POINT_TARGET_TEMPERATURE);
    return result;
  }

  SetpointConfig profile{TargetProfile::TARGET_PROFILE_LINKED, 16, 31, 17, 32};
  QueryArgs args;
  RangeResult range_result{RangeResult::RANGE_RESULT_ACCEPTED};
  bool has_targets{false};
  std::optional<climate::ClimateMode> requested_mode;
  std::optional<climate::ClimateFanMode> requested_fan;

 protected:
  void control(const climate::ClimateCall &call) override {
    this->requested_mode = call.get_mode();
    this->requested_fan = call.get_fan_mode();
    this->args =
        this->profile
            .encode(call.get_target_temperature_low(), call.get_target_temperature_high(), this->target_temperature_low,
                    this->target_temperature_high, this->requested_mode == climate::CLIMATE_MODE_HEAT_COOL)
            .value_or(QueryArgs{});
  }
};

TEST(DaikinMadokaClimate, CrossingAnEchoedBoundRebuildsTheLinkedPairBeforeValidation) {
  RangeClimate device;
  device.make_call().set_target_temperature_low(23).set_target_temperature_high(22).perform();
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_ACCEPTED);
  ASSERT_EQ(device.args.size(), 8u);
  EXPECT_EQ(device.args[0], 0x20);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(2)), 24);
  EXPECT_EQ(device.args[4], 0x21);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(6)), 23);

  device.make_call().set_target_temperature_low(21).set_target_temperature_high(20).perform();
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_ACCEPTED);
  ASSERT_EQ(device.args.size(), 8u);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(2)), 20);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(6)), 19);
}

TEST(DaikinMadokaClimate, CrossedEchoAllowsHeatAndCoolButCannotStartHeatCool) {
  RangeClimate device(22, 20);
  device.profile.profile = TargetProfile::TARGET_PROFILE_INDEPENDENT;
  for (auto mode : {climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_COOL}) {
    device.make_call().set_mode(mode).set_target_temperature_low(22).set_target_temperature_high(20).perform();
    EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_ACCEPTED);
    EXPECT_EQ(device.requested_mode, mode);
    EXPECT_FALSE(device.has_targets);
    EXPECT_TRUE(device.args.empty());
  }
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature_low(22)
      .set_target_temperature_high(20)
      .perform();
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_SUPPRESSED_START);
  EXPECT_FALSE(device.requested_mode.has_value());
  EXPECT_TRUE(device.args.empty());
}

TEST(DaikinMadokaClimate, InvalidPairCannotTurnOnOrPreventOff) {
  RangeClimate device;
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature_low(26)
      .set_target_temperature_high(24)
      .perform();
  EXPECT_TRUE(device.args.empty());
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_SUPPRESSED_START);
  EXPECT_FALSE(device.requested_mode.has_value());
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_OFF)
      .set_target_temperature_low(26)
      .set_target_temperature_high(24)
      .perform();
  EXPECT_TRUE(device.args.empty());
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_ACCEPTED);
  EXPECT_EQ(device.requested_mode, climate::CLIMATE_MODE_OFF);
}

TEST(DaikinMadokaClimate, InvalidTargetsCannotStartTheUnitOrBlockAnIndependentFanChange) {
  RangeClimate device;
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature(23)
      .set_fan_mode(climate::CLIMATE_FAN_LOW)
      .perform();
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_SUPPRESSED_START);
  EXPECT_FALSE(device.requested_mode.has_value());
  EXPECT_EQ(device.requested_fan, climate::CLIMATE_FAN_LOW);
  EXPECT_TRUE(device.args.empty());
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature_low(NAN)
      .set_target_temperature_high(24)
      .perform();
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_SUPPRESSED_START);
  EXPECT_FALSE(device.requested_mode.has_value());
  EXPECT_TRUE(device.args.empty());
  device.make_call().set_mode(climate::CLIMATE_MODE_OFF).set_target_temperature(23).perform();
  EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_ACCEPTED);
  EXPECT_EQ(device.requested_mode, climate::CLIMATE_MODE_OFF);
}

TEST(DaikinMadokaClimate, NonFiniteBoundsAreReportedWithoutAStart) {
  RangeClimate device;
  for (float value : {NAN, INFINITY, -INFINITY}) {
    device.make_call().set_target_temperature_low(value).set_target_temperature_high(24).perform();
    EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_INVALID_TARGET);
    EXPECT_FALSE(device.has_targets);
    EXPECT_TRUE(device.args.empty());
    device.make_call().set_mode(climate::CLIMATE_MODE_OFF).set_target_temperature_high(value).perform();
    EXPECT_EQ(device.range_result, RangeResult::RANGE_RESULT_INVALID_TARGET);
    EXPECT_EQ(device.requested_mode, climate::CLIMATE_MODE_OFF);
    EXPECT_FALSE(device.has_targets);
    EXPECT_TRUE(device.args.empty());
  }
}

}  // namespace esphome::daikin_madoka::testing
