#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/cover/position_calibration.h"

namespace esphome::cover::testing {

// Half the travel time only reaches a quarter of the way, then the cover speeds up.
static constexpr PositionCalibration::Point HALFWAY[] = {{0.0f, 0.0f}, {0.5f, 0.25f}, {1.0f, 1.0f}};
// A drum shutter whose slats close their gaps in the first tenth of the time.
static constexpr PositionCalibration::Point SHUTTER[] = {
    {0.0f, 0.0f}, {0.1f, 0.02f}, {0.5f, 0.3f}, {0.75f, 0.58f}, {1.0f, 1.0f}};

struct AdvanceCase {
  float position;
  float travel;
  float expected;
};

TEST(PositionCalibration, LinearWithoutPoints) {
  const PositionCalibration calibration;
  for (const auto &c : {AdvanceCase{0.5f, 0.25f, 0.75f}, AdvanceCase{0.5f, -0.25f, 0.25f},
                        AdvanceCase{0.9f, 0.5f, 1.0f}, AdvanceCase{0.1f, -0.5f, 0.0f}}) {
    EXPECT_FLOAT_EQ(calibration.advance(c.position, c.travel), c.expected)
        << "position " << c.position << ", travel " << c.travel;
  }
}

TEST(PositionCalibration, FollowsTheCurve) {
  PositionCalibration calibration;
  calibration.set_points(HALFWAY);
  for (const auto &c : {
           AdvanceCase{0.0f, 0.25f, 0.125f},      // within the first segment
           AdvanceCase{0.0f, 0.5f, 0.25f},        // onto the point
           AdvanceCase{0.125f, 0.375f, 0.4375f},  // across the point: time 0.25 to 0.625
           AdvanceCase{0.25f, 0.25f, 0.625f},     // from the point
           AdvanceCase{1.0f, -0.5f, 0.25f},       // closing uses the same curve
           AdvanceCase{0.625f, -0.5f, 0.125f},    // closing across the point
           AdvanceCase{0.4f, 0.0f, 0.4f},         // no time, no movement
       }) {
    EXPECT_FLOAT_EQ(calibration.advance(c.position, c.travel), c.expected)
        << "position " << c.position << ", travel " << c.travel;
  }
}

// on_opened, on_closed and cover.is_open compare with ==, so the ends must come out exact.
TEST(PositionCalibration, EndsAreExact) {
  PositionCalibration calibration;
  calibration.set_points(SHUTTER);
  for (const auto &c : {AdvanceCase{0.9f, 0.5f, 1.0f}, AdvanceCase{0.1f, -0.5f, 0.0f}, AdvanceCase{0.3f, 0.5f, 1.0f},
                        AdvanceCase{0.3f, -0.5f, 0.0f}, AdvanceCase{1.0f, 0.0f, 1.0f}, AdvanceCase{0.0f, 0.0f, 0.0f}}) {
    EXPECT_EQ(calibration.advance(c.position, c.travel), c.expected)
        << "position " << c.position << ", travel " << c.travel;
  }
}

// feedback keeps a cover short of an end it has no endstop for, with or without points.
TEST(PositionCalibration, KeepsWithinBounds) {
  PositionCalibration linear;
  PositionCalibration calibrated;
  calibrated.set_points(SHUTTER);
  for (const auto *calibration : {&linear, &calibrated}) {
    EXPECT_EQ(calibration->advance(0.9f, 0.5f, 0.0f, 0.99f), 0.99f);
    EXPECT_EQ(calibration->advance(0.1f, -0.5f, 0.01f, 1.0f), 0.01f);
  }
}

// A 16 s travel moves 0.001 of the way on each 16 ms loop; rounding must not build up over the travel.
TEST(PositionCalibration, SmallStepsAddUpToAFullTravel) {
  static constexpr float STEP = 0.001f;
  PositionCalibration calibration;
  calibration.set_points(SHUTTER);

  float position = 0.0f;
  for (int i = 0; i < 500; i++)
    position = calibration.advance(position, STEP);
  EXPECT_NEAR(position, 0.3f, 1e-4f);
  for (int i = 0; i < 250; i++)
    position = calibration.advance(position, STEP);
  EXPECT_NEAR(position, 0.58f, 1e-4f);
  for (int i = 0; i < 252; i++)
    position = calibration.advance(position, STEP);
  EXPECT_EQ(position, 1.0f);

  for (int i = 0; i < 500; i++)
    position = calibration.advance(position, -STEP);
  EXPECT_NEAR(position, 0.3f, 1e-4f);
  for (int i = 0; i < 502; i++)
    position = calibration.advance(position, -STEP);
  EXPECT_EQ(position, 0.0f);
}

// A NaN position must still end the table scan; the address sanitizer catches a read past the last point.
TEST(PositionCalibration, NanPositionEndsTheScan) {
  PositionCalibration calibration;
  calibration.set_points(SHUTTER);
  const float position = calibration.advance(NAN, 0.1f);
  EXPECT_FALSE(position < 0.0f || position > 1.0f);
}

}  // namespace esphome::cover::testing
