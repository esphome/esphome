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
  EXPECT_EQ(decode_status(data.data(), data.size(), this->state_), DecodeResult::DECODE_RESULT_CHANGED);
  EXPECT_TRUE(this->state_.status_valid);
  EXPECT_TRUE(this->state_.follow_me);
  EXPECT_TRUE(this->state_.filter_alert);
  EXPECT_FALSE(this->state_.display_on);
  EXPECT_EQ(this->state_.error_code, 7);
  EXPECT_EQ(decode_status(data.data(), data.size(), this->state_), DecodeResult::DECODE_RESULT_UNCHANGED);
}

TEST_F(ApplianceDataTest, ShortRepliesLeaveTheStateAlone) {
  const auto data = reply(18, {{16, 7}});
  EXPECT_EQ(decode_status(data.data(), data.size(), this->state_), DecodeResult::DECODE_RESULT_TOO_SHORT);
  EXPECT_FALSE(this->state_.status_valid);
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
  EXPECT_EQ(this->state_.water_pump, 1);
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
  EXPECT_EQ(this->group_(MideaGroup::MIDEA_GROUP_4, 21, {}), DecodeResult::DECODE_RESULT_UNCHANGED);
  EXPECT_TRUE(std::isnan(this->state_.total_energy));
}

TEST_F(ApplianceDataTest, HumidityPowerAndLouvers) {
  this->group_(MideaGroup::MIDEA_GROUP_5, 13, {{4, 45}, {8, 100}, {10, 1}});
  EXPECT_FLOAT_EQ(this->state_.indoor_humidity, 45);
  EXPECT_FLOAT_EQ(this->state_.outdoor_fan_speed, 800);
  EXPECT_EQ(this->state_.defrost, 1);
  this->group_(MideaGroup::MIDEA_GROUP_5, 13, {});
  EXPECT_TRUE(std::isnan(this->state_.indoor_humidity));
  this->group_(MideaGroup::MIDEA_GROUP_7, 14, {{10, 0x2C}, {11, 0x01}});
  EXPECT_FLOAT_EQ(this->state_.outdoor_unit_power, 300);
  this->group_(MideaGroup::MIDEA_GROUP_11, 15, {{9, 90}, {12, 0xF0}});
  EXPECT_FLOAT_EQ(this->state_.horizontal_louver_angle, 90);
  EXPECT_TRUE(std::isnan(this->state_.vertical_louver_angle));
}

}  // namespace esphome::midea::ac::testing
