#include <gtest/gtest.h>
#include <cmath>

#include "esphome/components/magnetic_variation/magnetic_variation.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::magnetic_variation::testing {

struct Point {
  float latitude;
  float longitude;
  float altitude;
  float year;
  float variation;
};

// Expected values from a direct port of NOAA's geomag code with the WMM2025 coefficients
static constexpr Point POINTS[] = {
    {47.6205f, -122.3493f, 0.0f, 2025.25f, 15.0656f}, {-33.87f, 151.21f, 0.0f, 2026.9f, 12.8301f},
    {-31.95f, 115.86f, 0.0f, 2026.9f, -1.4737f},      {80.0f, 0.0f, 0.0f, 2025.0f, 1.2815f},
    {0.0f, 120.0f, 0.0f, 2025.0f, -0.1583f},          {-80.0f, 240.0f, 0.0f, 2025.0f, 68.7754f},
    {80.0f, 0.0f, 100000.0f, 2027.5f, 2.1605f},       {0.0f, 120.0f, 100000.0f, 2027.5f, -0.2259f},
    {-80.0f, 240.0f, 100000.0f, 2027.5f, 67.9316f},   {51.5f, -0.13f, 3000.0f, 2029.9f, 1.7353f},
};

TEST(MagneticVariation, MatchesTheModel) {
  for (const auto &point : POINTS) {
    EXPECT_NEAR(MagneticVariationSensor::calculate(point.latitude, point.longitude, point.altitude, point.year),
                point.variation, 0.001f)
        << point.latitude << ", " << point.longitude;
  }
}

TEST(MagneticVariation, HoldsDatesAfterTheModelAtItsEnd) {
  EXPECT_FLOAT_EQ(MagneticVariationSensor::calculate(-45.0f, 170.0f, 0.0f, 2031.0f),
                  MagneticVariationSensor::calculate(-45.0f, 170.0f, 0.0f, 2030.0f));
}

TEST(MagneticVariation, IsNanAtAPole) {
  EXPECT_TRUE(std::isnan(MagneticVariationSensor::calculate(90.0f, 0.0f, 0.0f, 2026.0f)));
}

struct Fixture {
  sensor::Sensor latitude;
  sensor::Sensor longitude;
  MagneticVariationSensor component;
  int published{0};

  Fixture() {
    this->component.set_latitude_sensor(&this->latitude);
    this->component.set_longitude_sensor(&this->longitude);
    this->component.set_update_distance(10000.0f);
    this->component.add_on_state_callback([this](float) { this->published++; });
    this->component.setup();
  }

  void move(float latitude, float longitude) {
    this->latitude.publish_state(latitude);
    this->longitude.publish_state(longitude);
    this->component.loop();
  }
};

TEST(MagneticVariation, PublishesOnTheFirstPosition) {
  Fixture f;
  f.move(-33.87f, 151.21f);
  EXPECT_EQ(f.published, 1);
  EXPECT_FALSE(std::isnan(f.component.get_state()));
}

TEST(MagneticVariation, IgnoresMovesShorterThanTheUpdateDistance) {
  Fixture f;
  f.move(-33.87f, 151.21f);
  // About 5.6 km north and 4.6 km east
  f.move(-33.82f, 151.26f);
  EXPECT_EQ(f.published, 1);
}

TEST(MagneticVariation, RecalculatesAfterTheUpdateDistance) {
  Fixture f;
  f.move(-33.87f, 151.21f);
  // About 11 km north
  f.move(-33.77f, 151.21f);
  EXPECT_EQ(f.published, 2);
}

TEST(MagneticVariation, MeasuresAcrossTheAntimeridian) {
  Fixture f;
  f.move(-17.0f, 179.99f);
  f.move(-17.0f, -179.99f);
  EXPECT_EQ(f.published, 1);
}

TEST(MagneticVariation, RecalculatesAfterLeavingAPole) {
  Fixture f;
  f.move(90.0f, 0.0f);
  // About 1.1 km from the pole
  f.move(89.99f, 0.0f);
  EXPECT_EQ(f.published, 2);
  EXPECT_FALSE(std::isnan(f.component.get_state()));
}

TEST(MagneticVariation, WaitsForBothCoordinates) {
  Fixture f;
  f.latitude.publish_state(-33.87f);
  f.component.loop();
  EXPECT_EQ(f.published, 0);
}

}  // namespace esphome::magnetic_variation::testing
