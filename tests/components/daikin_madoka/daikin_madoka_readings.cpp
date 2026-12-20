#include <gtest/gtest.h>

#include <array>
#include <initializer_list>
#include <vector>

#include "esphome/components/daikin_madoka/daikin_madoka_readings.h"

namespace esphome::daikin_madoka::testing {

static void reply(MadokaReadings &readings, uint16_t command, std::initializer_list<uint8_t> fields) {
  std::vector<uint8_t> message{uint8_t(MESSAGE_HEADER_SIZE + fields.size()), 0, uint8_t(command >> 8),
                               uint8_t(command)};
  message.insert(message.end(), fields);
  readings.parse_readings(message);
}

TEST(DaikinMadokaReadings, OnlyRequestsConfiguredBackgroundGroups) {
  MadokaReadings readings;
  binary_sensor::BinarySensor warning;
  sensor::Sensor ring;
  text_sensor::TextSensor firmware, capabilities;
  for (auto cmd : {0x0100, 0x0302, 0x0130, 0x0000}) {
    EXPECT_FALSE(readings.has_background_reading(cmd));
  }
  readings.set_warning_binary_sensor(&warning);
  EXPECT_TRUE(readings.has_background_reading(0x0100));
  EXPECT_FALSE(readings.has_background_reading(0x0302));
  readings.set_ring_brightness_sensor(&ring);
  readings.set_firmware_version_text_sensor(&firmware);
  readings.set_capability_flags_text_sensor(&capabilities);
  EXPECT_TRUE(readings.has_background_reading(0x0302));
  EXPECT_TRUE(readings.has_background_reading(0x0130));
  EXPECT_TRUE(readings.has_background_reading(0x0000));
}

TEST(DaikinMadokaReadings, MissingPowerIsUnknownAndCanRecoverToTheSameValue) {
  MadokaReadings readings;
  binary_sensor::BinarySensor power;
  sensor::Sensor room;
  readings.set_power_binary_sensor(&power);
  readings.set_room_temperature_sensor(&room);
  reply(readings, 0x0110, {0x40, 1, 0x85});
  EXPECT_FLOAT_EQ(room.state, -5);
  reply(readings, 0x0020, {0x20, 1, 1});
  EXPECT_TRUE(power.state);
  reply(readings, 0x0020, {0x20, 1, 2});
  EXPECT_FALSE(power.has_state());
  reply(readings, 0x0020, {0x20, 1, 1});
  ASSERT_TRUE(power.has_state());
  EXPECT_TRUE(power.state);
  readings.clear_group(0x0020);
  EXPECT_FALSE(power.has_state());
  EXPECT_TRUE(room.has_state());
  reply(readings, 0x0110, {0x40, 1, 0x7F});
  EXPECT_FALSE(room.has_state());
}

TEST(DaikinMadokaReadings, DistinguishesHeatingAndCoolingTargetsAndLimits) {
  MadokaReadings readings;
  sensor::Sensor heat, cool, heat_min, cool_min, heat_max, cool_max, mode, gap;
  binary_sensor::BinarySensor restricted;
  readings.set_heating_target_sensor(&heat);
  readings.set_cooling_target_sensor(&cool);
  readings.set_heating_minimum_sensor(&heat_min);
  readings.set_cooling_minimum_sensor(&cool_min);
  readings.set_heating_maximum_sensor(&heat_max);
  readings.set_cooling_maximum_sensor(&cool_max);
  readings.set_setpoint_mode_sensor(&mode);
  readings.set_minimum_gap_sensor(&gap);
  readings.set_range_enabled_binary_sensor(&restricted);
  reply(readings, 0x0040,
        {
            0x20, 2, 11, 0,    0x21, 2, 10,   128,     // Cooling and heating
            0x30, 1, 0,  0x31, 1,    0, 0x32, 1,   1,  // Linked with a one-degree gap
            0xA2, 2, 8,  128,  0xA3, 2, 8,    0,       // Minimums
            0xB2, 2, 16, 0,    0xB3, 2, 15,   128,     // Maximums
        });
  EXPECT_FLOAT_EQ(heat.state, 21);
  EXPECT_FLOAT_EQ(cool.state, 22);
  EXPECT_FLOAT_EQ(heat_min.state, 16);
  EXPECT_FLOAT_EQ(cool_min.state, 17);
  EXPECT_FLOAT_EQ(heat_max.state, 31);
  EXPECT_FLOAT_EQ(cool_max.state, 32);
  EXPECT_FLOAT_EQ(mode.state, 0);
  EXPECT_FLOAT_EQ(gap.state, 1);
  ASSERT_TRUE(restricted.has_state());
  EXPECT_FALSE(restricted.state);
  readings.clear_group(0x0040);
  EXPECT_FALSE(heat.has_state());
  EXPECT_FALSE(cool.has_state());
  EXPECT_FALSE(restricted.has_state());
}

TEST(DaikinMadokaReadings, FanChannelsCanDiffer) {
  MadokaReadings readings;
  text_sensor::TextSensor heat, cool, heat_mask, cool_mask;
  readings.set_heating_fan_text_sensor(&heat);
  readings.set_cooling_fan_text_sensor(&cool);
  readings.set_heating_fan_mask_text_sensor(&heat_mask);
  readings.set_cooling_fan_mask_text_sensor(&cool_mask);
  reply(readings, 0x0050, {0x20, 1, 5, 0x21, 1, 1, 0x12, 1, 0x1D, 0x13, 1, 0x0C});
  EXPECT_EQ(heat.state, "Low");
  EXPECT_EQ(cool.state, "High");
  EXPECT_EQ(heat_mask.state, "0C");
  EXPECT_EQ(cool_mask.state, "1D");
  reply(readings, 0x0050, {0x20, 1, 6, 0x21, 1, 0});
  EXPECT_FALSE(cool.has_state());
  EXPECT_EQ(heat.state, "Auto");
}

TEST(DaikinMadokaReadings, MaintenanceFlagsClearOnlyOnAValidReading) {
  MadokaReadings readings;
  binary_sensor::BinarySensor cleaning, element, automatic, dustbox, replacement;
  text_sensor::TextSensor flags;
  readings.set_filter_cleaning_binary_sensor(&cleaning);
  readings.set_clean_element_binary_sensor(&element);
  readings.set_self_cleaning_filter_binary_sensor(&automatic);
  readings.set_dustbox_binary_sensor(&dustbox);
  readings.set_filter_replacement_binary_sensor(&replacement);
  readings.set_maintenance_flags_text_sensor(&flags);
  const std::array indicators{&cleaning, &element, &automatic, &dustbox, &replacement};
  for (size_t bit = 0; bit < indicators.size(); ++bit) {
    reply(readings, 0x0100, {0x62, 1, uint8_t(1U << bit)});
    for (size_t i = 0; i < indicators.size(); ++i) {
      ASSERT_TRUE(indicators[i]->has_state());
      EXPECT_EQ(indicators[i]->state, i == bit);
    }
  }
  EXPECT_EQ(flags.state, "10");
  reply(readings, 0x0100, {0x62, 1, 0xFF});
  EXPECT_FALSE(flags.has_state());
  EXPECT_FALSE(replacement.has_state());
  reply(readings, 0x0100, {0x62, 1, 0});
  ASSERT_TRUE(replacement.has_state());
  EXPECT_FALSE(replacement.state);
  EXPECT_EQ(flags.state, "00");
}

TEST(DaikinMadokaReadings, OperatingStatusUsesIndependentRegisters) {
  struct Indicator {
    uint8_t tag;
    uint8_t mask;
    void (MadokaReadings::*attach)(binary_sensor::BinarySensor *);
  };
  constexpr Indicator indicators[] = {
      {0x40, 1, &MadokaReadings::set_centralized_control_binary_sensor},
      {0x40, 2, &MadokaReadings::set_forced_thermo_off_binary_sensor},
      {0x40, 4, &MadokaReadings::set_backup_operation_binary_sensor},
      {0x40, 8, &MadokaReadings::set_commissioning_binary_sensor},
      {0x41, 1, &MadokaReadings::set_quick_start_binary_sensor},
      {0x41, 2, &MadokaReadings::set_test_operation_binary_sensor},
      {0x41, 4, &MadokaReadings::set_defrost_hot_start_binary_sensor},
      {0x41, 8, &MadokaReadings::set_duty_rotation_binary_sensor},
      {0x42, 1, &MadokaReadings::set_setback_active_binary_sensor},
      {0x61, 1, &MadokaReadings::set_schedule_enabled_binary_sensor},
      {0x61, 2, &MadokaReadings::set_holiday_enabled_binary_sensor},
  };
  for (const auto &indicator : indicators) {
    MadokaReadings readings;
    binary_sensor::BinarySensor flag;
    (readings.*indicator.attach)(&flag);
    reply(readings, 0x0100, {indicator.tag, 1, indicator.mask});
    ASSERT_TRUE(flag.has_state());
    EXPECT_TRUE(flag.state);
    reply(readings, 0x0100, {indicator.tag, 1, 0});
    EXPECT_FALSE(flag.state);
    readings.clear_group(0x0100);
    EXPECT_FALSE(flag.has_state());
  }
}

TEST(DaikinMadokaReadings, AStoredFaultCodeCanOutliveTheFault) {
  MadokaReadings readings;
  text_sensor::TextSensor active, last;
  binary_sensor::BinarySensor error, warning, alarm;
  readings.set_active_fault_text_sensor(&active);
  readings.set_last_fault_text_sensor(&last);
  readings.set_error_binary_sensor(&error);
  readings.set_warning_binary_sensor(&warning);
  readings.set_alarm_binary_sensor(&alarm);
  reply(readings, 0x0100, {0x50, 1, 5, 0x90, 4, 0, 'A', '1', 3});
  EXPECT_TRUE(error.state);
  ASSERT_TRUE(warning.has_state());
  EXPECT_FALSE(warning.state);
  EXPECT_TRUE(alarm.state);
  EXPECT_EQ(active.state, "A1-03");
  reply(readings, 0x0100, {0x50, 1, 0, 0x90, 4, 0, 'A', '1', 3});
  EXPECT_EQ(active.state, "None");
  EXPECT_EQ(last.state, "A1-03");
  reply(readings, 0x0100, {0x50, 1, 2, 0x90, 4, 0, 'A', '1', 100});
  EXPECT_TRUE(warning.state);
  EXPECT_FALSE(active.has_state());
  EXPECT_FALSE(last.has_state());
  readings.clear_group(0x0100);
  EXPECT_FALSE(warning.has_state());
}

TEST(DaikinMadokaReadings, RingOnlyReplyPreservesScreenLevels) {
  MadokaReadings readings;
  sensor::Sensor contrast, brightness, ring;
  readings.set_display_contrast_sensor(&contrast);
  readings.set_display_brightness_sensor(&brightness);
  readings.set_ring_brightness_sensor(&ring);
  reply(readings, 0x0302, {0x31, 1, 5, 0x32, 1, 19, 0x33, 1, 7});
  reply(readings, 0x0302, {0x33, 1, 0});
  EXPECT_FLOAT_EQ(contrast.state, 5);
  EXPECT_FLOAT_EQ(brightness.state, 19);
  EXPECT_FLOAT_EQ(ring.state, 0);
  reply(readings, 0x0302, {0x31, 1, 20, 0x32, 1, 0, 0x33, 1, 0xFF});
  EXPECT_FALSE(contrast.has_state());
  EXPECT_FLOAT_EQ(brightness.state, 0);
  EXPECT_FALSE(ring.has_state());
}

TEST(DaikinMadokaReadings, VersionAndCapabilityReportsExpireIndependently) {
  MadokaReadings readings;
  text_sensor::TextSensor firmware, ble, api, capabilities;
  readings.set_firmware_version_text_sensor(&firmware);
  readings.set_ble_version_text_sensor(&ble);
  readings.set_api_version_text_sensor(&api);
  readings.set_capability_flags_text_sensor(&capabilities);
  reply(readings, 0x0130, {0x45, 3, 1, 10, 2, 0x46, 2, 1, 6});
  reply(readings, 0x0000, {0x40, 3, 1, 2, 3, 0x10, 1, 0x01, 0x11, 1, 0xAF, 0x12, 1, 0x22, 0x13, 1, 0});
  EXPECT_EQ(firmware.state, "1.10.2");
  EXPECT_EQ(ble.state, "1.6");
  EXPECT_EQ(api.state, "1.2.3");
  EXPECT_EQ(capabilities.state, "01 AF 22 00");
  readings.clear_group(0x0130);
  EXPECT_FALSE(firmware.has_state());
  EXPECT_FALSE(ble.has_state());
  EXPECT_TRUE(api.has_state());
  readings.clear_readings();
  EXPECT_FALSE(api.has_state());
  EXPECT_FALSE(capabilities.has_state());
}

}  // namespace esphome::daikin_madoka::testing
