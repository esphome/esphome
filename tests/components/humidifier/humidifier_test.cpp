#include <cmath>

#include <gtest/gtest.h>

#include "esphome/components/humidifier/humidifier.h"

namespace esphome::humidifier {

class TestHumidifier : public Humidifier {
 public:
  int requests{0};
  HumidifierCommand last_command;

 protected:
  void control(const HumidifierCommand &command) override {
    this->requests++;
    this->last_command = command;
  }
};

TEST(HumidifierWrapper, ApplyDispatchesWithoutPublishing) {
  TestHumidifier humidifier;
  static const char *const MODES[] = {"Silent", "Turbo"};
  humidifier.set_modes(MODES);
  int updates = 0;
  humidifier.add_on_state_callback([&]() { updates++; });

  HumidifierCommand command;
  command.on = true;
  command.target_humidity = 55;
  command.mode = 0;

  EXPECT_TRUE(humidifier.apply(command));
  EXPECT_EQ(humidifier.requests, 1);
  EXPECT_EQ(updates, 0);
  EXPECT_FALSE(humidifier.is_on());
  EXPECT_FALSE(humidifier.has_state());
}

TEST(HumidifierWrapper, InvalidCommandDoesNotDispatch) {
  TestHumidifier humidifier;
  static const char *const MODES[] = {"Silent"};
  humidifier.set_modes(MODES);
  int updates = 0;
  humidifier.add_on_state_callback([&]() { updates++; });

  HumidifierCommand command;
  command.on = true;
  command.target_humidity = 55;
  command.mode = 1;

  EXPECT_FALSE(humidifier.apply(command));
  EXPECT_EQ(humidifier.requests, 0);
  EXPECT_EQ(updates, 0);
}

TEST(HumidifierWrapper, ConfirmedStatePublishesAndMarksPowerKnown) {
  TestHumidifier humidifier;
  static const char *const MODES[] = {"Silent"};
  humidifier.set_modes(MODES);
  int updates = 0;
  humidifier.add_on_state_callback([&]() { updates++; });

  HumidifierCommand state;
  state.on = true;
  state.target_humidity = 55;
  state.mode = 0;

  EXPECT_TRUE(humidifier.publish_confirmed_state(state));
  EXPECT_TRUE(humidifier.is_on());
  EXPECT_TRUE(humidifier.has_state());
  EXPECT_EQ(updates, 1);
}

TEST(HumidifierWrapper, PartialConfirmedStateKeepsValidFields) {
  TestHumidifier humidifier;
  static const char *const MODES[] = {"Silent"};
  humidifier.set_modes(MODES);
  humidifier.set_humidity_range(0, 100, 5);
  int updates = 0;
  humidifier.add_on_state_callback([&]() { updates++; });

  HumidifierCommand state;
  state.on = true;
  state.target_humidity = 33;  // Invalid on a 5% grid, but the on/off and mode are valid.
  state.mode = 0;

  EXPECT_FALSE(humidifier.publish_confirmed_state(state));
  EXPECT_TRUE(humidifier.is_on());
  EXPECT_TRUE(humidifier.has_state());
  EXPECT_TRUE(std::isnan(humidifier.target_humidity()));
  EXPECT_STREQ(humidifier.mode(), "Silent");
  EXPECT_EQ(updates, 1);
}

TEST(HumidifierWrapper, RejectedTargetDoesNotKeepTheOldSetpoint) {
  TestHumidifier humidifier;
  humidifier.set_humidity_range(0, 100, 5);
  int updates = 0;
  humidifier.add_on_state_callback([&]() { updates++; });

  HumidifierCommand valid;
  valid.target_humidity = 55;
  EXPECT_TRUE(humidifier.publish_confirmed_state(valid));
  EXPECT_EQ(humidifier.target_humidity(), 55);
  EXPECT_EQ(updates, 1);

  HumidifierCommand invalid;
  invalid.target_humidity = 33;
  EXPECT_FALSE(humidifier.publish_confirmed_state(invalid));
  EXPECT_TRUE(std::isnan(humidifier.target_humidity()));
  EXPECT_EQ(updates, 2);
}

TEST(HumidifierWrapper, InvalidOnlyConfirmedStatePublishesUnknownTarget) {
  TestHumidifier humidifier;
  humidifier.set_humidity_range(0, 100, 5);
  int updates = 0;
  humidifier.add_on_state_callback([&]() { updates++; });

  HumidifierCommand state;
  state.target_humidity = 33;

  EXPECT_FALSE(humidifier.publish_confirmed_state(state));
  EXPECT_TRUE(std::isnan(humidifier.target_humidity()));
  EXPECT_EQ(updates, 1);
}

TEST(HumidifierWrapper, HumidityOnlyUpdateDoesNotMakePowerKnown) {
  TestHumidifier humidifier;
  int updates = 0;
  humidifier.add_on_state_callback([&]() { updates++; });

  EXPECT_TRUE(humidifier.set_current_humidity(40));
  EXPECT_FALSE(humidifier.has_state());
  EXPECT_EQ(updates, 1);
}

}  // namespace esphome::humidifier
