#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "esphome/components/humidifier/humidifier_model.h"

namespace esphome::humidifier::testing {

static const char *const MODES[] = {"Silent", "Turbo"};

TEST(HumidifierModel, AppliesValidCommandsAtomically) {
  HumidifierModel model;
  model.set_modes(MODES, 2);
  EXPECT_FALSE(model.is_on());
  EXPECT_FALSE(model.is_active());

  HumidifierCommand command;
  command.on = true;
  ASSERT_TRUE(model.apply(command));
  EXPECT_TRUE(model.is_on());
  EXPECT_FALSE(model.is_active());

  model.set_active(true);
  command = {};
  command.target_humidity = 0;
  ASSERT_TRUE(model.apply(command));
  EXPECT_EQ(model.target_humidity(), 0);
  EXPECT_TRUE(model.is_on());
  EXPECT_TRUE(model.is_active());

  command = {};
  command.target_humidity = 100;
  command.mode = 0;
  ASSERT_TRUE(model.apply(command));
  EXPECT_EQ(model.target_humidity(), 100);
  EXPECT_STREQ(model.mode(), "Silent");

  command = {};
  command.on = false;
  command.mode = 2;
  EXPECT_FALSE(model.apply(command));
  EXPECT_TRUE(model.is_on());
  EXPECT_STREQ(model.mode(), "Silent");
}

TEST(HumidifierModel, RejectsInvalidHumidityAndModes) {
  HumidifierModel model;
  model.set_modes(MODES, 2);
  HumidifierCommand command;

  command.target_humidity = 101;
  EXPECT_FALSE(model.apply(command));
  command.target_humidity = -1;
  EXPECT_FALSE(model.apply(command));
  command.target_humidity = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FALSE(model.apply(command));
  command.target_humidity = std::numeric_limits<float>::infinity();
  EXPECT_FALSE(model.apply(command));

  command = {};
  command.mode = 2;
  EXPECT_FALSE(model.apply(command));
}

TEST(HumidifierModel, TracksCurrentHumidityIndependentlyOfTargetRange) {
  HumidifierModel model;
  model.set_modes(MODES, 2);
  EXPECT_FALSE(model.set_current_humidity(101));
  EXPECT_TRUE(std::isnan(model.current_humidity()));
  EXPECT_TRUE(model.set_current_humidity(45));
  EXPECT_EQ(model.current_humidity(), 45);
  EXPECT_FALSE(model.set_current_humidity(std::numeric_limits<float>::quiet_NaN()));
  EXPECT_TRUE(std::isnan(model.current_humidity()));
  EXPECT_TRUE(model.set_current_humidity(45));
  EXPECT_FALSE(model.set_current_humidity(101));
  EXPECT_TRUE(std::isnan(model.current_humidity()));
}

TEST(HumidifierModel, InvalidRangeKeepsTheConfiguredRange) {
  HumidifierModel model;
  ASSERT_TRUE(model.set_humidity_range(30, 70, 5.0f));

  EXPECT_FALSE(model.set_humidity_range(70, 30, 1.0f));
  EXPECT_FALSE(model.set_humidity_range(0, 100, 0.0f));
  EXPECT_FALSE(model.set_humidity_range(0, 100, 101.0f));
  EXPECT_FALSE(model.set_humidity_range(-1, 50, 1.0f));
  EXPECT_FALSE(model.set_humidity_range(0, 101, 1.0f));
  EXPECT_FALSE(model.set_humidity_range(0, 100, 7.0f));
  EXPECT_FALSE(model.set_humidity_range(30, 70, 3.0f));
  EXPECT_FALSE(model.set_humidity_range(0, 100, std::numeric_limits<float>::quiet_NaN()));

  EXPECT_EQ(model.min_humidity(), 30);
  EXPECT_EQ(model.max_humidity(), 70);
  EXPECT_EQ(model.humidity_step(), 5.0f);
}

TEST(HumidifierModel, ValidatesTargetAgainstConfiguredRange) {
  HumidifierModel model;
  model.set_modes(MODES, 2);
  model.set_humidity_range(30, 70, 5.0f);
  EXPECT_EQ(model.min_humidity(), 30);
  EXPECT_EQ(model.max_humidity(), 70);
  EXPECT_EQ(model.humidity_step(), 5.0f);

  HumidifierCommand command;
  command.target_humidity = 35.0f;
  ASSERT_TRUE(model.apply(command));

  command.on = true;
  command.target_humidity = 33;
  EXPECT_FALSE(model.apply(command));
  EXPECT_FALSE(model.is_on());
  EXPECT_EQ(model.target_humidity(), 35.0f);

  command.target_humidity = 29;
  EXPECT_FALSE(model.apply(command));
  command.target_humidity = 71;
  EXPECT_FALSE(model.apply(command));
}

}  // namespace esphome::humidifier::testing
