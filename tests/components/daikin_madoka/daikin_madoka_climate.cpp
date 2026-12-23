#include <gtest/gtest.h>

#include "esphome/components/daikin_madoka/daikin_madoka_setpoint.h"

namespace esphome::daikin_madoka::testing {

class RangeClimate : public climate::Climate {
 public:
  RangeClimate() {
    this->add_on_control_callback(
        [this](climate::ClimateCall &call) { this->suppressed_start = SetpointConfig::normalize_range(call, 21, 22); });
  }

  climate::ClimateTraits traits() override {
    climate::ClimateTraits result;
    result.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT_COOL});
    result.set_supported_fan_modes({climate::CLIMATE_FAN_LOW});
    result.add_feature_flags(climate::CLIMATE_SUPPORTS_TWO_POINT_TARGET_TEMPERATURE);
    return result;
  }

  SetpointConfig profile{TargetProfile::TARGET_PROFILE_LINKED, 16, 31, 17, 32};
  QueryArgs args;
  bool suppressed_start{false};
  std::optional<climate::ClimateMode> requested_mode;
  std::optional<climate::ClimateFanMode> requested_fan;

 protected:
  void control(const climate::ClimateCall &call) override {
    this->requested_mode = call.get_mode();
    this->requested_fan = call.get_fan_mode();
    this->args =
        this->profile.encode(call.get_target_temperature_low(), call.get_target_temperature_high(), 21, 22, true)
            .value_or(QueryArgs{});
  }
};

TEST(DaikinMadokaClimate, CrossingAnEchoedBoundRebuildsTheLinkedPairBeforeValidation) {
  RangeClimate device;
  device.make_call().set_target_temperature_low(23).set_target_temperature_high(22).perform();
  EXPECT_FALSE(device.suppressed_start);
  ASSERT_EQ(device.args.size(), 8u);
  EXPECT_EQ(device.args[0], 0x20);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(2)), 24);
  EXPECT_EQ(device.args[4], 0x21);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(6)), 23);

  device.make_call().set_target_temperature_low(21).set_target_temperature_high(20).perform();
  EXPECT_FALSE(device.suppressed_start);
  ASSERT_EQ(device.args.size(), 8u);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(2)), 20);
  EXPECT_FLOAT_EQ(decode_setpoint(std::span<const uint8_t>(device.args.begin(), device.args.size()).subspan(6)), 19);
}

TEST(DaikinMadokaClimate, InvalidPairCannotTurnOnOrPreventOff) {
  RangeClimate device;
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature_low(26)
      .set_target_temperature_high(24)
      .perform();
  EXPECT_TRUE(device.args.empty());
  EXPECT_TRUE(device.suppressed_start);
  EXPECT_FALSE(device.requested_mode.has_value());
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_OFF)
      .set_target_temperature_low(26)
      .set_target_temperature_high(24)
      .perform();
  EXPECT_TRUE(device.args.empty());
  EXPECT_FALSE(device.suppressed_start);
  EXPECT_EQ(device.requested_mode, climate::CLIMATE_MODE_OFF);
}

TEST(DaikinMadokaClimate, InvalidTargetsCannotStartTheUnitOrBlockAnIndependentFanChange) {
  RangeClimate device;
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature(23)
      .set_fan_mode(climate::CLIMATE_FAN_LOW)
      .perform();
  EXPECT_TRUE(device.suppressed_start);
  EXPECT_FALSE(device.requested_mode.has_value());
  EXPECT_EQ(device.requested_fan, climate::CLIMATE_FAN_LOW);
  EXPECT_TRUE(device.args.empty());
  device.make_call()
      .set_mode(climate::CLIMATE_MODE_HEAT_COOL)
      .set_target_temperature_low(NAN)
      .set_target_temperature_high(24)
      .perform();
  EXPECT_TRUE(device.suppressed_start);
  EXPECT_FALSE(device.requested_mode.has_value());
  EXPECT_TRUE(device.args.empty());
  device.make_call().set_target_temperature_low(NAN).perform();
  EXPECT_FALSE(device.suppressed_start);
  device.make_call().set_mode(climate::CLIMATE_MODE_OFF).set_target_temperature(23).perform();
  EXPECT_FALSE(device.suppressed_start);
  EXPECT_EQ(device.requested_mode, climate::CLIMATE_MODE_OFF);
}

}  // namespace esphome::daikin_madoka::testing
