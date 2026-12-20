#include <gtest/gtest.h>

#include <algorithm>

#include "esphome/components/binary_sensor/automation.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/hal.h"

namespace esphome::binary_sensor::testing {

// The stages wait on the real millis(), so every wait is at least 50 ms away from a threshold
static constexpr uint32_t STAGE1_MS = 100;
static constexpr uint32_t STAGE2_MS = 250;
static constexpr uint32_t SHORT_MIN_MS = 20;

static int short_clicks = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static int stage1_fired = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static int stage2_fired = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static void on_short_click() { short_clicks++; }
static void on_stage1() { stage1_fired++; }
static void on_stage2() { stage2_fired++; }

/// Waits, then runs whatever the scheduler has due, as the main loop would
static void run_scheduler_after(uint32_t ms) {
  delay(ms);
  App.scheduler.call(millis());
}

/// A sensor with two on_long_press stages and an on_short_click, as codegen builds them
class LongPressTriggerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    short_clicks = 0;
    stage1_fired = 0;
    stage2_fired = 0;
    this->sensor_.publish_state(false);
  }

  void set_up_triggers_() {
    this->stage1_.setup();
    this->stage2_.setup();
    this->short_click_.setup();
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
  LongPressState state_;
  FireCallback<on_stage1, LongPressStage> stage1_{&this->sensor_, &this->state_, STAGE1_MS};
  FireCallback<on_stage2, LongPressStage> stage2_{&this->sensor_, &this->state_, STAGE2_MS};
  FireCallback<on_short_click, ShortClick> short_click_{&this->sensor_, &this->state_, SHORT_MIN_MS};
};

TEST_F(LongPressTriggerTest, TapFiresShortClickOnRelease) {
  this->set_up_triggers_();
  this->sensor_.publish_state(true);
  run_scheduler_after(50);
  EXPECT_EQ(short_clicks, 0);
  this->sensor_.publish_state(false);
  EXPECT_EQ(short_clicks, 1);
  EXPECT_EQ(stage1_fired, 0);
  EXPECT_EQ(stage2_fired, 0);
}

TEST_F(LongPressTriggerTest, StageFiresWhileHeldAndNothingOnRelease) {
  this->set_up_triggers_();
  this->sensor_.publish_state(true);
  run_scheduler_after(STAGE1_MS + 50);
  // Fired before the release
  EXPECT_EQ(stage1_fired, 1);
  this->sensor_.publish_state(false);
  App.scheduler.call(millis());
  EXPECT_EQ(short_clicks, 0);
  EXPECT_EQ(stage2_fired, 0);
}

TEST_F(LongPressTriggerTest, StagesFireInTurnAndOnlyOnce) {
  this->set_up_triggers_();
  this->hold_for_(STAGE2_MS + 200);
  EXPECT_EQ(stage1_fired, 1);
  EXPECT_EQ(stage2_fired, 1);
  EXPECT_EQ(short_clicks, 0);
}

TEST_F(LongPressTriggerTest, ReleaseCancelsLaterStages) {
  this->set_up_triggers_();
  this->hold_for_(STAGE1_MS + 50);
  run_scheduler_after(STAGE2_MS);
  EXPECT_EQ(stage1_fired, 1);
  EXPECT_EQ(stage2_fired, 0);
}

TEST_F(LongPressTriggerTest, TapAfterLongPressIsAShortClick) {
  this->set_up_triggers_();
  this->hold_for_(STAGE1_MS + 50);
  this->hold_for_(50);
  EXPECT_EQ(stage1_fired, 1);
  EXPECT_EQ(short_clicks, 1);
}

TEST_F(LongPressTriggerTest, PressUnderMinLengthIsIgnored) {
  this->set_up_triggers_();
  this->sensor_.publish_state(true);
  this->sensor_.publish_state(false);
  EXPECT_EQ(short_clicks, 0);
  this->hold_for_(SHORT_MIN_MS + 30);
  EXPECT_EQ(short_clicks, 1);
}

TEST_F(LongPressTriggerTest, ButtonHeldAtSetupDoesNothingUntilPressedAgain) {
  this->sensor_.publish_state(true);
  this->set_up_triggers_();
  run_scheduler_after(STAGE1_MS + 50);
  this->sensor_.publish_state(false);
  App.scheduler.call(millis());
  EXPECT_EQ(stage1_fired, 0);
  EXPECT_EQ(short_clicks, 0);
  this->hold_for_(50);
  EXPECT_EQ(short_clicks, 1);
}

TEST_F(LongPressTriggerTest, InvalidateCancelsAPendingStage) {
  this->set_up_triggers_();
  this->sensor_.publish_state(true);
  run_scheduler_after(STAGE1_MS / 2);
  this->sensor_.invalidate_state();
  run_scheduler_after(STAGE2_MS + 50);
  EXPECT_EQ(stage1_fired, 0);
  EXPECT_EQ(stage2_fired, 0);
  EXPECT_EQ(short_clicks, 0);
}

TEST_F(LongPressTriggerTest, PressAfterInvalidateWorks) {
  this->set_up_triggers_();
  this->sensor_.publish_state(true);
  this->sensor_.invalidate_state();
  // The first value after unknown is an initial state, so its callbacks are not called
  this->sensor_.publish_state(false);
  EXPECT_EQ(short_clicks, 0);
  this->hold_for_(50);
  EXPECT_EQ(short_clicks, 1);
  this->hold_for_(STAGE1_MS + 50);
  EXPECT_EQ(stage1_fired, 1);
}

TEST_F(LongPressTriggerTest, ShortClickIsOptional) {
  // A stage without any on_short_click, as on_long_press is allowed alone
  LongPressState state;
  FireCallback<on_stage1, LongPressStage> stage{&this->sensor_, &state, STAGE1_MS};
  stage.setup();
  this->hold_for_(STAGE1_MS + 50);
  EXPECT_EQ(stage1_fired, 1);
}

}  // namespace esphome::binary_sensor::testing
