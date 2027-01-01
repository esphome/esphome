#include <cmath>

#include <gtest/gtest.h>

#include "esphome/components/humidifier/humidifier.h"

namespace esphome::humidifier {

class TestHumidifier final : public Humidifier {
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

  HumidifierCommand command;
  command.on = true;
  command.target_humidity = 55;
  command.mode = 0;

  EXPECT_TRUE(humidifier.apply(command));
  EXPECT_EQ(humidifier.requests, 1);
  EXPECT_FALSE(humidifier.is_on());
  EXPECT_FALSE(humidifier.has_state());
}

TEST(HumidifierWrapper, InvalidCommandDoesNotDispatch) {
  TestHumidifier humidifier;
  static const char *const MODES[] = {"Silent"};
  humidifier.set_modes(MODES);

  HumidifierCommand command;
  command.on = true;
  command.target_humidity = 55;
  command.mode = 1;

  EXPECT_FALSE(humidifier.apply(command));
  EXPECT_EQ(humidifier.requests, 0);
}

TEST(HumidifierWrapper, EmptyCommandDoesNotDispatch) {
  TestHumidifier humidifier;
  EXPECT_FALSE(humidifier.apply(HumidifierCommand{}));
  EXPECT_EQ(humidifier.requests, 0);
}

TEST(HumidifierWrapper, ConfirmedStatePublishesAndMarksPowerKnown) {
  TestHumidifier humidifier;
  static const char *const MODES[] = {"Silent"};
  humidifier.set_modes(MODES);

  HumidifierCommand state;
  state.on = true;
  state.target_humidity = 55;
  state.mode = 0;

  EXPECT_TRUE(humidifier.publish_confirmed_state(state));
  EXPECT_TRUE(humidifier.is_on());
  EXPECT_TRUE(humidifier.has_state());
}

TEST(HumidifierWrapper, PartialConfirmedStateKeepsValidFields) {
  TestHumidifier humidifier;
  static const char *const MODES[] = {"Silent"};
  humidifier.set_modes(MODES);
  humidifier.set_humidity_range(0, 100, 5);

  HumidifierCommand state;
  state.on = true;
  state.target_humidity = 150;  // Not a humidity, but the on/off and mode are valid.
  state.mode = 0;

  EXPECT_FALSE(humidifier.publish_confirmed_state(state));
  EXPECT_TRUE(humidifier.is_on());
  EXPECT_TRUE(humidifier.has_state());
  EXPECT_TRUE(std::isnan(humidifier.target_humidity()));
  EXPECT_STREQ(humidifier.mode(), "Silent");
}

TEST(HumidifierWrapper, RejectedTargetDoesNotKeepTheOldSetpoint) {
  TestHumidifier humidifier;
  humidifier.set_humidity_range(0, 100, 5);

  HumidifierCommand valid;
  valid.target_humidity = 55;
  EXPECT_TRUE(humidifier.publish_confirmed_state(valid));
  EXPECT_EQ(humidifier.target_humidity(), 55);

  HumidifierCommand invalid;
  invalid.target_humidity = 150;
  EXPECT_FALSE(humidifier.publish_confirmed_state(invalid));
  EXPECT_TRUE(std::isnan(humidifier.target_humidity()));
}

TEST(HumidifierWrapper, ConfirmedTargetOffTheCommandGridIsKept) {
  TestHumidifier humidifier;
  humidifier.set_humidity_range(30, 70, 5);

  HumidifierCommand state;
  state.target_humidity = 33;  // Set on the device itself, off the 5% grid.
  EXPECT_TRUE(humidifier.publish_confirmed_state(state));
  EXPECT_EQ(humidifier.target_humidity(), 33);

  state.target_humidity = 20;  // Below the range clients may request.
  EXPECT_TRUE(humidifier.publish_confirmed_state(state));
  EXPECT_EQ(humidifier.target_humidity(), 20);
}

TEST(HumidifierWrapper, EmptyConfirmedStateIsIgnored) {
  TestHumidifier humidifier;
  EXPECT_FALSE(humidifier.publish_confirmed_state({}));
  EXPECT_FALSE(humidifier.has_state());
}

TEST(HumidifierWrapper, HumidityOnlyUpdateDoesNotMakePowerKnown) {
  TestHumidifier humidifier;

  EXPECT_TRUE(humidifier.set_current_humidity(40));
  EXPECT_FALSE(humidifier.has_state());
}

}  // namespace esphome::humidifier
