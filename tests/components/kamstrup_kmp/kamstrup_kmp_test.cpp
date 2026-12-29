#include <gtest/gtest.h>

#include "esphome/components/kamstrup_kmp/kamstrup_kmp.h"

namespace esphome::kamstrup_kmp::testing {

// KMP unit codes as sent by the meter
static constexpr uint8_t KMP_KWH = 2;
static constexpr uint8_t KMP_MWH = 3;
static constexpr uint8_t KMP_GJ = 8;
static constexpr uint8_t KMP_M3 = 40;
static constexpr uint8_t KMP_GJ_X10 = 57;

TEST(KamstrupHeatEnergy, SameUnitIsUnchanged) {
  EXPECT_FLOAT_EQ(convert_heat_energy(12.345f, KMP_GJ, StringRef("GJ")), 12.345f);
  // A user with an MWh meter who already set unit_of_measurement: MWh
  EXPECT_FLOAT_EQ(convert_heat_energy(12.345f, KMP_MWH, StringRef("MWh")), 12.345f);
}

TEST(KamstrupHeatEnergy, MeterUnitIsConvertedToSensorUnit) {
  EXPECT_FLOAT_EQ(convert_heat_energy(10.0f, KMP_MWH, StringRef("GJ")), 36.0f);
  EXPECT_FLOAT_EQ(convert_heat_energy(500.0f, KMP_KWH, StringRef("GJ")), 1.8f);
  EXPECT_FLOAT_EQ(convert_heat_energy(36.0f, KMP_GJ, StringRef("MWh")), 10.0f);
  EXPECT_FLOAT_EQ(convert_heat_energy(2.0f, KMP_GJ_X10, StringRef("GJ")), 20.0f);
}

TEST(KamstrupHeatEnergy, CaloriesUseTheHomeAssistantSpelling) {
  EXPECT_FLOAT_EQ(convert_heat_energy(4.184f, KMP_GJ, StringRef("cal")), 1e9f);
  EXPECT_FLOAT_EQ(convert_heat_energy(4.184f, KMP_GJ, StringRef("kcal")), 1e6f);
  EXPECT_FLOAT_EQ(convert_heat_energy(4.184f, KMP_GJ, StringRef("Mcal")), 1e3f);
  EXPECT_FLOAT_EQ(convert_heat_energy(4.184f, KMP_GJ, StringRef("Gcal")), 1.0f);
}

TEST(KamstrupHeatEnergy, UnknownUnitKeepsRawValue) {
  EXPECT_FLOAT_EQ(convert_heat_energy(12.345f, 0, StringRef("GJ")), 12.345f);
  EXPECT_FLOAT_EQ(convert_heat_energy(12.345f, KMP_M3, StringRef("GJ")), 12.345f);
  EXPECT_FLOAT_EQ(convert_heat_energy(12.345f, KMP_GJ, StringRef("custom")), 12.345f);
  EXPECT_FLOAT_EQ(convert_heat_energy(12.345f, KMP_GJ, StringRef("")), 12.345f);
}

}  // namespace esphome::kamstrup_kmp::testing
