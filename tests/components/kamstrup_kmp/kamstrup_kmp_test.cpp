#include <gtest/gtest.h>

#include "esphome/components/kamstrup_kmp/kamstrup_kmp.h"

namespace esphome::kamstrup_kmp::testing {

// KMP unit codes as sent by the meter
static constexpr uint8_t KMP_KWH = 2;
static constexpr uint8_t KMP_MWH = 3;
static constexpr uint8_t KMP_GJ = 8;
static constexpr uint8_t KMP_M3 = 40;
static constexpr uint8_t KMP_GJ_X10 = 57;

struct Conversion {
  float value;
  uint8_t meter_unit;
  const char *sensor_unit;
  float expected;
};

class KamstrupHeatEnergyTest : public ::testing::TestWithParam<Conversion> {};

TEST_P(KamstrupHeatEnergyTest, ConvertsToTheSensorUnit) {
  const Conversion &c = GetParam();
  EXPECT_FLOAT_EQ(convert_heat_energy(c.value, c.meter_unit, StringRef(c.sensor_unit)), c.expected);
}

INSTANTIATE_TEST_SUITE_P(Conversions, KamstrupHeatEnergyTest,
                         ::testing::Values(
                             // Same unit, including an MWh meter with unit_of_measurement: MWh
                             Conversion{12.345f, KMP_GJ, "GJ", 12.345f}, Conversion{12.345f, KMP_MWH, "MWh", 12.345f},
                             // Meter unit converted to the sensor unit
                             Conversion{10.0f, KMP_MWH, "GJ", 36.0f}, Conversion{500.0f, KMP_KWH, "GJ", 1.8f},
                             Conversion{36.0f, KMP_GJ, "MWh", 10.0f}, Conversion{2.0f, KMP_GJ_X10, "GJ", 20.0f},
                             // Calories use the Home Assistant spelling
                             Conversion{4.184f, KMP_GJ, "cal", 1e9f}, Conversion{4.184f, KMP_GJ, "kcal", 1e6f},
                             Conversion{4.184f, KMP_GJ, "Mcal", 1e3f}, Conversion{4.184f, KMP_GJ, "Gcal", 1.0f},
                             // A meter unit that is no energy unit keeps the raw value
                             Conversion{12.345f, 0, "GJ", 12.345f}, Conversion{12.345f, KMP_M3, "GJ", 12.345f}));

}  // namespace esphome::kamstrup_kmp::testing
