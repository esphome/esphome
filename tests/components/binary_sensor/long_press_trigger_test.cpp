#include <gtest/gtest.h>

#include <algorithm>

#include "esphome/components/binary_sensor/automation.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::binary_sensor::testing {

// The long press waits on the real millis(), so every wait is at least 50 ms away from a threshold
static constexpr uint32_t LONG_PRESS_MS = 100;
static constexpr uint32_t SHORT_MIN_MS = 20;

static int short_clicks = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static int long_presses = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static void on_short_click() { short_clicks++; }
static void on_long_press() { long_presses++; }

static const LongPressAutomation WITH_SHORT_CLICK{on_long_press, on_short_click, LONG_PRESS_MS, SHORT_MIN_MS};
static const LongPressAutomation LONG_PRESS_ONLY{on_long_press, nullptr, LONG_PRESS_MS, 0};

/// Waits, then runs whatever the scheduler has due, as the main loop would
static void run_scheduler_after(uint32_t ms) {
  delay(ms);
  App.scheduler.call(millis());
}

/// A sensor with on_long_press and on_short_click, as codegen builds it
class LongPressTriggerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    short_clicks = 0;
    long_presses = 0;
    // As codegen sets it unless trigger_on_initial_state is configured
    this->sensor_.set_trigger_on_initial_state(false);
    this->sensor_.publish_state(false);
  }

  void set_up_tracker_(const LongPressAutomation *automation = &WITH_SHORT_CLICK) {
    this->tracker_.set_long_press(automation);
    this->tracker_.setup();
  }

  /// Holds the button for `length` ms with the scheduler running, then releases it
  void hold_for_(uint32_t length) {
    this->sensor_.publish_state(true);
    uint32_t held = 0;
    while (held < length) {
      uint32_t step = std::min<uint32_t>(10, length - held);
      run_scheduler_after(step);
      held += step;
    }
    this->sensor_.publish_state(false);
    App.scheduler.call(millis());
  }

  BinarySensor sensor_;
  PressTracker tracker_{&this->sensor_, nullptr, nullptr, 0};
};

TEST_F(LongPressTriggerTest, TapFiresShortClickOnRelease) {
  this->set_up_tracker_();
  this->sensor_.publish_state(true);
  run_scheduler_after(50);
  EXPECT_EQ(short_clicks, 0);
  this->sensor_.publish_state(false);
  EXPECT_EQ(short_clicks, 1);
  EXPECT_EQ(long_presses, 0);
}

TEST_F(LongPressTriggerTest, LongPressFiresWhileHeldAndNothingOnRelease) {
  this->set_up_tracker_();
  this->sensor_.publish_state(true);
  run_scheduler_after(LONG_PRESS_MS + 50);
  // Fired before the release
  EXPECT_EQ(long_presses, 1);
  this->sensor_.publish_state(false);
  App.scheduler.call(millis());
  EXPECT_EQ(short_clicks, 0);
}

TEST_F(LongPressTriggerTest, LongHoldFiresOnce) {
  this->set_up_tracker_();
  this->hold_for_(LONG_PRESS_MS * 4);
  EXPECT_EQ(long_presses, 1);
  EXPECT_EQ(short_clicks, 0);
}

TEST_F(LongPressTriggerTest, ReleaseBeforeMinLengthCancelsLongPress) {
  this->set_up_tracker_();
  this->hold_for_(LONG_PRESS_MS / 2);
  run_scheduler_after(LONG_PRESS_MS);
  EXPECT_EQ(long_presses, 0);
  EXPECT_EQ(short_clicks, 1);
}

TEST_F(LongPressTriggerTest, TapAfterLongPressIsAShortClick) {
  this->set_up_tracker_();
  this->hold_for_(LONG_PRESS_MS + 50);
  this->hold_for_(50);
  EXPECT_EQ(long_presses, 1);
  EXPECT_EQ(short_clicks, 1);
}

TEST_F(LongPressTriggerTest, PressUnderMinLengthIsIgnored) {
  this->set_up_tracker_();
  this->sensor_.publish_state(true);
  this->sensor_.publish_state(false);
  EXPECT_EQ(short_clicks, 0);
  this->hold_for_(SHORT_MIN_MS + 30);
  EXPECT_EQ(short_clicks, 1);
}

TEST_F(LongPressTriggerTest, ButtonHeldAtSetupDoesNothingUntilPressedAgain) {
  this->sensor_.publish_state(true);
  this->set_up_tracker_();
  run_scheduler_after(LONG_PRESS_MS + 50);
  this->sensor_.publish_state(false);
  App.scheduler.call(millis());
  EXPECT_EQ(long_presses, 0);
  EXPECT_EQ(short_clicks, 0);
  this->hold_for_(50);
  EXPECT_EQ(short_clicks, 1);
}

TEST_F(LongPressTriggerTest, FirstStateIsNotAPress) {
  // trigger_on_initial_state with a sensor that starts ON (e.g. after a delayed_on filter)
  BinarySensor sensor;
  sensor.set_trigger_on_initial_state(true);
  PressTracker tracker{&sensor, nullptr, nullptr, 0};
  tracker.set_long_press(&WITH_SHORT_CLICK);
  tracker.setup();
  sensor.publish_state(true);
  run_scheduler_after(LONG_PRESS_MS + 50);
  sensor.publish_state(false);
  App.scheduler.call(millis());
  EXPECT_EQ(long_presses, 0);
  EXPECT_EQ(short_clicks, 0);
}

TEST_F(LongPressTriggerTest, InvalidateCancelsAPendingLongPress) {
  this->set_up_tracker_();
  this->sensor_.publish_state(true);
  run_scheduler_after(LONG_PRESS_MS / 2);
  this->sensor_.invalidate_state();
  run_scheduler_after(LONG_PRESS_MS + 50);
  EXPECT_EQ(long_presses, 0);
  EXPECT_EQ(short_clicks, 0);
}

TEST_F(LongPressTriggerTest, PressAfterInvalidateWorks) {
  this->set_up_tracker_();
  this->sensor_.publish_state(true);
  this->sensor_.invalidate_state();
  // The first value after unknown is not an edge
  this->sensor_.publish_state(false);
  EXPECT_EQ(short_clicks, 0);
  this->hold_for_(50);
  EXPECT_EQ(short_clicks, 1);
  this->hold_for_(LONG_PRESS_MS + 50);
  EXPECT_EQ(long_presses, 1);
}

TEST_F(LongPressTriggerTest, ShortClickIsOptional) {
  this->set_up_tracker_(&LONG_PRESS_ONLY);
  this->hold_for_(50);
  this->hold_for_(LONG_PRESS_MS + 50);
  EXPECT_EQ(long_presses, 1);
  EXPECT_EQ(short_clicks, 0);
}

}  // namespace esphome::binary_sensor::testing
