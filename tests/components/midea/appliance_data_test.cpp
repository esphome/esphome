#include <gtest/gtest.h>

#include <cmath>
#include <initializer_list>
#include <utility>
#include <vector>

#include "esphome/components/midea/appliance_data.h"

namespace esphome::midea::ac::testing {

using Bytes = std::initializer_list<std::pair<uint8_t, uint8_t>>;

// A reply of `size` zero bytes with the given {offset, value} pairs set
static std::vector<uint8_t> reply(uint8_t size, Bytes bytes) {
  std::vector<uint8_t> data(size, 0);
  for (const auto &[offset, value] : bytes)
    data[offset] = value;
  return data;
}

class ApplianceDataTest : public ::testing::Test {
 protected:
  DecodeResult group_(MideaGroup group, uint8_t size, Bytes bytes,
                      MideaEnergyFormat format = MideaEnergyFormat::MIDEA_ENERGY_FORMAT_BCD) {
    const auto data = reply(size, bytes);
    return decode_group(group, data.data(), data.size(), format, this->state_);
  }
  ApplianceState state_{};
};

TEST_F(ApplianceDataTest, StatusFields) {
  const auto data = reply(19, {{8, 0x80}, {13, 0x20}, {14, 0x70}, {16, 7}});
  EXPECT_EQ(decode_status(data.data(), data.size(), this->state_), DecodeResult::DECODE_RESULT_OK);
  EXPECT_TRUE(this->state_.status_valid);
  EXPECT_TRUE(this->state_.follow_me);
  EXPECT_TRUE(this->state_.filter_alert);
  EXPECT_FALSE(this->state_.display_on);
  EXPECT_EQ(this->state_.error_code, 7);
}

TEST_F(ApplianceDataTest, ShortRepliesLeaveTheStateAlone) {
  const auto data = reply(18, {{16, 7}});
  EXPECT_EQ(decode_status(data.data(), data.size(), this->state_), DecodeResult::DECODE_RESULT_TOO_SHORT);
  EXPECT_FALSE(this->state_.status_valid);
  EXPECT_EQ(this->state_.error_code, 0);
  EXPECT_EQ(this->group_(MideaGroup::MIDEA_GROUP_1, 16, {{4, 50}}), DecodeResult::DECODE_RESULT_TOO_SHORT);
  EXPECT_TRUE(std::isnan(this->state_.compressor_frequency));
}

TEST_F(ApplianceDataTest, CompressorAndFans) {
  this->group_(MideaGroup::MIDEA_GROUP_1, 17, {{4, 50}, {5, 55}, {7, 3}, {8, 230}, {11, 50}, {12, 40}, {14, 70}});
  EXPECT_FLOAT_EQ(this->state_.compressor_frequency, 50);
  EXPECT_FLOAT_EQ(this->state_.compressor_target_frequency, 55);
  EXPECT_FLOAT_EQ(this->state_.compressor_current, 3);
  EXPECT_FLOAT_EQ(this->state_.compressor_voltage, 230);
  EXPECT_FLOAT_EQ(this->state_.indoor_coil_temperature, 10);
  EXPECT_FLOAT_EQ(this->state_.outdoor_coil_temperature, -5);
  EXPECT_FLOAT_EQ(this->state_.discharge_temperature, 70);
  this->group_(MideaGroup::MIDEA_GROUP_2, 11, {{4, 100}, {5, 90}, {8, 0x10}});
  EXPECT_FLOAT_EQ(this->state_.indoor_fan_target_speed, 800);
  EXPECT_FLOAT_EQ(this->state_.indoor_fan_speed, 720);
  EXPECT_TRUE(this->state_.water_pump);
}

TEST_F(ApplianceDataTest, BcdEnergy) {
  this->group_(MideaGroup::MIDEA_GROUP_4, 21,
               {{4, 0x01},
                {5, 0x23},
                {6, 0x45},
                {7, 0x67},
                {8, 0xFF},
                {14, 0x02},
                {15, 0x50},
                {16, 0x01},
                {17, 0x23},
                {18, 0x45}});
  EXPECT_FLOAT_EQ(this->state_.total_energy, 12345.67f);
  EXPECT_FLOAT_EQ(this->state_.current_energy, 2.5f);
  EXPECT_FLOAT_EQ(this->state_.real_time_power, 1234.5f);
}

TEST_F(ApplianceDataTest, BinaryEnergy) {
  this->group_(MideaGroup::MIDEA_GROUP_4, 21, {{6, 0x04}, {7, 0x0A}, {15, 25}, {17, 0x30}, {18, 0x39}},
               MideaEnergyFormat::MIDEA_ENERGY_FORMAT_BINARY);
  EXPECT_FLOAT_EQ(this->state_.total_energy, 103.4f);
  EXPECT_FLOAT_EQ(this->state_.current_energy, 2.5f);
  EXPECT_FLOAT_EQ(this->state_.real_time_power, 1234.5f);
}

// Binary 102.4 kWh is valid BCD by chance; 103.4 kWh is not, which must take the wrong value back
TEST_F(ApplianceDataTest, BinaryEnergyReadAsBcdBecomesUnknown) {
  this->group_(MideaGroup::MIDEA_GROUP_4, 21, {{6, 0x04}, {7, 0x00}});
  EXPECT_FLOAT_EQ(this->state_.total_energy, 4);
  EXPECT_EQ(this->group_(MideaGroup::MIDEA_GROUP_4, 21, {{6, 0x04}, {7, 0x0A}}), DecodeResult::DECODE_RESULT_NOT_BCD);
  EXPECT_TRUE(std::isnan(this->state_.total_energy));
  EXPECT_TRUE(std::isnan(this->state_.current_energy));
  EXPECT_TRUE(std::isnan(this->state_.real_time_power));
}

TEST_F(ApplianceDataTest, AllZeroEnergyStaysUnknown) {
  EXPECT_EQ(this->group_(MideaGroup::MIDEA_GROUP_4, 21, {}), DecodeResult::DECODE_RESULT_OK);
  EXPECT_TRUE(std::isnan(this->state_.total_energy));
}

TEST_F(ApplianceDataTest, HumidityPowerAndLouvers) {
  this->group_(MideaGroup::MIDEA_GROUP_5, 13, {{4, 45}, {8, 100}, {10, 1}});
  EXPECT_FLOAT_EQ(this->state_.indoor_humidity, 45);
  EXPECT_FLOAT_EQ(this->state_.outdoor_fan_speed, 800);
  EXPECT_TRUE(this->state_.defrost);
  this->group_(MideaGroup::MIDEA_GROUP_5, 13, {});
  EXPECT_TRUE(std::isnan(this->state_.indoor_humidity));
  this->group_(MideaGroup::MIDEA_GROUP_7, 14, {{10, 0x2C}, {11, 0x01}});
  EXPECT_FLOAT_EQ(this->state_.outdoor_unit_power, 300);
  this->group_(MideaGroup::MIDEA_GROUP_11, 15, {{9, 90}, {12, 0xF0}});
  EXPECT_FLOAT_EQ(this->state_.horizontal_louver_angle, 90);
  EXPECT_TRUE(std::isnan(this->state_.vertical_louver_angle));
}

TEST_F(ApplianceDataTest, StatusFieldsOfTheControls) {
  auto data = reply(22, {{3, 0x80 | 55}, {8, 0x40}, {9, 0x28}, {10, 0x04}, {19, 0x80 | 60}});
  decode_status(data.data(), data.size(), this->state_);
  EXPECT_EQ(this->state_.fan_speed, 55);
  EXPECT_EQ(this->state_.aux_heat_mode, MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_AUX_ONLY);
  EXPECT_TRUE(this->state_.purifier);
  EXPECT_TRUE(this->state_.fahrenheit);
  EXPECT_EQ(this->state_.target_humidity, 60);
  data[8] = 0;
  data[19] = 40;
  decode_status(data.data(), 21, this->state_);  // too short to carry it
  EXPECT_EQ(this->state_.aux_heat_mode, MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_AUX_HEAT);
  EXPECT_EQ(this->state_.target_humidity, 60);
}

TEST(MideaProperties, EntriesStopAtTheEndOfTheReply) {
  const uint8_t data[] = {0x42, 0x00, 0x00, 1, 2, 0xE3, 0x00, 0x10, 2, 1, 1, 0x18, 0x00, 0x00, 2, 1};
  const uint8_t *it = data;
  const uint8_t *const end = data + sizeof(data);
  PropertyEntry entry;
  ASSERT_TRUE(next_property(it, end, entry));
  EXPECT_EQ(entry.id, 0x0042);
  EXPECT_EQ(entry.size, 1);
  EXPECT_EQ(entry.value[0], 2);
  ASSERT_TRUE(next_property(it, end, entry));
  EXPECT_EQ(entry.id, 0x00E3);
  EXPECT_EQ(entry.result, 0x10);
  EXPECT_FALSE(next_property(it, end, entry));  // its value has 2 bytes, only 1 is left
  EXPECT_FALSE(next_property(it, it + 3, entry));
}

TEST(MideaProperties, DecodeValues) {
  uint8_t decoded = 9;
  const uint8_t off_ieco[] = {1, 0}, on_ieco[] = {1, 1}, one[] = {1}, two[] = {2}, three[] = {3};
  EXPECT_FALSE(decode_property(MideaProperty::MIDEA_PROPERTY_IECO, one, 1, decoded));
  EXPECT_FALSE(decode_property(MideaProperty::MIDEA_PROPERTY_SOUND, one, 0, decoded));
  EXPECT_EQ(decoded, 9);
  EXPECT_TRUE(decode_property(MideaProperty::MIDEA_PROPERTY_IECO, off_ieco, 2, decoded));
  EXPECT_EQ(decoded, 0);
  EXPECT_TRUE(decode_property(MideaProperty::MIDEA_PROPERTY_IECO, on_ieco, 2, decoded));
  EXPECT_EQ(decoded, 1);
  decode_property(MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY, one, 1, decoded);
  EXPECT_EQ(decoded, 0);
  decode_property(MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY, two, 1, decoded);
  EXPECT_EQ(decoded, 1);
  decode_property(MideaProperty::MIDEA_PROPERTY_OUT_SILENT, three, 1, decoded);
  EXPECT_EQ(decoded, 1);
}

TEST(MideaProperties, EncodeValues) {
  uint8_t raw[MAX_PROPERTY_SIZE]{};
  EXPECT_EQ(encode_property(MideaProperty::MIDEA_PROPERTY_IECO, 1, 5, raw), 13);
  EXPECT_EQ(raw[0], 0);
  EXPECT_EQ(raw[1], 5);
  EXPECT_EQ(raw[2], 1);
  EXPECT_EQ(encode_property(MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY, 0, 5, raw), 1);
  EXPECT_EQ(raw[0], 1);
  EXPECT_EQ(encode_property(MideaProperty::MIDEA_PROPERTY_OUT_SILENT, 1, 5, raw), 1);
  EXPECT_EQ(raw[0], 3);
  EXPECT_EQ(encode_property(MideaProperty::MIDEA_PROPERTY_SOUND, 1, 5, raw), 1);
  EXPECT_EQ(raw[0], 1);
}

TEST(MideaProperties, SettingBehindAnOnFlag) {
  uint8_t decoded = 9;
  const uint8_t off[] = {0}, on_short[] = {1}, on[] = {1, 60};
  EXPECT_FALSE(decode_property(MideaProperty::MIDEA_PROPERTY_FRESH_AIR, on_short, 1, decoded));
  EXPECT_EQ(decoded, 9);
  EXPECT_TRUE(decode_property(MideaProperty::MIDEA_PROPERTY_CASCADE, off, 1, decoded));
  EXPECT_EQ(decoded, 0);
  EXPECT_TRUE(decode_property(MideaProperty::MIDEA_PROPERTY_FRESH_AIR, on, 2, decoded));
  EXPECT_EQ(decoded, 60);
  uint8_t raw[MAX_PROPERTY_SIZE]{};
  EXPECT_EQ(encode_property(MideaProperty::MIDEA_PROPERTY_CASCADE, 2, 1, raw), 2);
  EXPECT_EQ(raw[0], 1);
  EXPECT_EQ(raw[1], 2);
  EXPECT_EQ(encode_property(MideaProperty::MIDEA_PROPERTY_FRESH_AIR, 0, 1, raw), 3);
  EXPECT_EQ(raw[0], 0);
  EXPECT_EQ(raw[2], 0xFF);
}

static int8_t option_of(MideaProperty prop, uint8_t value, uint8_t levels = 5) {
  return find_option(prop, select_options(prop, levels), value);
}

TEST(MideaProperties, SelectOptions) {
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_SWING_UD_ANGLE, 50), 3);
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_SWING_LR_ANGLE, 70), 4);  // nearest: 75
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_FRESH_AIR, 0), 0);
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_FRESH_AIR, 1), 1);  // on, so not Off
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_FRESH_AIR, 255), 4);
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_RATE_SELECT, 75, 2), 1);
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_RATE_SELECT, 75, 5), -1);
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_BREEZE_CONTROL, 0), -1);
  EXPECT_EQ(option_of(MideaProperty::MIDEA_PROPERTY_SOUND, 1), -1);
  EXPECT_EQ(option_value(select_options(MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY_DIRECTION, 5), 1), 2);
}

}  // namespace esphome::midea::ac::testing
