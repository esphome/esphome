#include <cmath>

#include "../common.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::period_delta::testing {

TEST_F(PeriodDeltaTest, HourlyStartDropsMinutesAndSeconds) {
  const time_t now = make_utc(2026, 5, 4, 13, 27, 45);
  EXPECT_EQ(period_start(this->local_(now), PERIOD_DELTA_PERIOD_HOURLY), make_utc(2026, 5, 4, 13));
  EXPECT_EQ(next_period_start(make_utc(2026, 5, 4, 23), PERIOD_DELTA_PERIOD_HOURLY), make_utc(2026, 5, 5));
}

TEST_F(PeriodDeltaTest, DailyStartIsLocalMidnight) {
  time::set_global_tz(make_us_eastern());
  // 03:00 UTC on 5 May is 23:00 on 4 May in New York.
  const time_t now = make_utc(2026, 5, 5, 3);
  EXPECT_EQ(period_start(this->local_(now), PERIOD_DELTA_PERIOD_DAILY), make_utc(2026, 5, 4, 4));
}

TEST_F(PeriodDeltaTest, DailyPeriodFollowsDaylightSaving) {
  time::set_global_tz(make_us_eastern());
  const time_t spring = make_utc(2026, 3, 8, 5);
  EXPECT_EQ(next_period_start(spring, PERIOD_DELTA_PERIOD_DAILY) - spring, 23 * 3600);
  const time_t autumn = make_utc(2026, 11, 1, 4);
  EXPECT_EQ(next_period_start(autumn, PERIOD_DELTA_PERIOD_DAILY) - autumn, 25 * 3600);
}

TEST_F(PeriodDeltaTest, WeekStartsOnMonday) {
  // Sunday 1 November 2026 belongs to the week starting Monday 26 October.
  EXPECT_EQ(period_start(this->local_(make_utc(2026, 11, 1, 12)), PERIOD_DELTA_PERIOD_WEEKLY), make_utc(2026, 10, 26));
  EXPECT_EQ(period_start(this->local_(make_utc(2026, 10, 26, 0, 0, 1)), PERIOD_DELTA_PERIOD_WEEKLY),
            make_utc(2026, 10, 26));
  EXPECT_EQ(next_period_start(make_utc(2026, 12, 28), PERIOD_DELTA_PERIOD_WEEKLY), make_utc(2027, 1, 4));
}

TEST_F(PeriodDeltaTest, MonthlyAndYearlyBoundaries) {
  EXPECT_EQ(period_start(this->local_(make_utc(2028, 2, 29, 8)), PERIOD_DELTA_PERIOD_MONTHLY), make_utc(2028, 2, 1));
  EXPECT_EQ(next_period_start(make_utc(2028, 2, 1), PERIOD_DELTA_PERIOD_MONTHLY), make_utc(2028, 3, 1));
  EXPECT_EQ(next_period_start(make_utc(2026, 12, 1), PERIOD_DELTA_PERIOD_MONTHLY), make_utc(2027, 1, 1));
  EXPECT_EQ(period_start(this->local_(make_utc(2026, 7, 14)), PERIOD_DELTA_PERIOD_YEARLY), make_utc(2026, 1, 1));
  EXPECT_EQ(next_period_start(make_utc(2026, 1, 1), PERIOD_DELTA_PERIOD_YEARLY), make_utc(2027, 1, 1));
}

TEST_F(PeriodDeltaTest, AddsUpTheRiseOfTheSource) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_fixed_interval(60000);
  delta.set_restore(false);
  delta.setup();

  delta.process_(100.0f);
  EXPECT_FLOAT_EQ(delta.state, 0.0f);
  delta.process_(101.5f);
  delta.process_(103.0f);
  EXPECT_FLOAT_EQ(delta.state, 3.0f);
  delta.process_(NAN);
  EXPECT_FLOAT_EQ(delta.state, 3.0f);
}

TEST_F(PeriodDeltaTest, SourceResetCountsTheNewValue) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_fixed_interval(60000);
  delta.set_restore(false);
  delta.setup();

  delta.process_(100.0f);
  delta.process_(105.0f);
  delta.process_(2.0f);
  EXPECT_FLOAT_EQ(delta.state, 7.0f);
}

TEST_F(PeriodDeltaTest, SmallDropIsNotCountedTwice) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_fixed_interval(60000);
  delta.set_restore(false);
  delta.setup();

  delta.process_(100.0f);
  delta.process_(99.5f);
  delta.process_(100.5f);
  EXPECT_FLOAT_EQ(delta.state, 0.5f);
}

TEST_F(PeriodDeltaTest, FollowsSourceSensor) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_fixed_interval(60000);
  delta.set_restore(false);
  delta.setup();

  this->source_.publish_state(10.0f);
  this->source_.publish_state(12.0f);
  EXPECT_FLOAT_EQ(delta.state, 2.0f);
}

TEST_F(PeriodDeltaTest, CurrentReportRestartsAtZero) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_fixed_interval(60000);
  delta.set_restore(false);
  delta.setup();

  delta.process_(10.0f);
  delta.process_(14.0f);
  delta.end_period_(true);
  EXPECT_FLOAT_EQ(delta.state, 0.0f);
  delta.process_(15.0f);
  EXPECT_FLOAT_EQ(delta.state, 1.0f);
}

TEST_F(PeriodDeltaTest, PreviousReportPublishesOnlyAtTheBoundary) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_fixed_interval(60000);
  delta.set_report(PERIOD_DELTA_REPORT_PREVIOUS);
  delta.set_restore(false);
  delta.setup();
  EXPECT_FALSE(delta.has_state());

  delta.process_(10.0f);
  delta.process_(14.0f);
  EXPECT_FALSE(delta.has_state());
  delta.end_period_(true);
  EXPECT_FLOAT_EQ(delta.state, 4.0f);
  delta.process_(15.0f);
  EXPECT_FLOAT_EQ(delta.state, 4.0f);
  delta.end_period_(false);
  EXPECT_TRUE(std::isnan(delta.state));
}

TEST_F(PeriodDeltaTest, IntervalTimerEndsThePeriod) {
  TestablePeriodDeltaSensor delta(&this->source_);
  // The first run comes within half the interval and the second a whole interval later.
  delta.set_fixed_interval(100);
  delta.set_report(PERIOD_DELTA_REPORT_PREVIOUS);
  delta.set_restore(false);
  delta.setup();

  delta.process_(10.0f);
  delta.process_(13.0f);
  App.scheduler.call(millis());
  delay(60);  // NOLINT
  App.scheduler.call(millis());
  EXPECT_FLOAT_EQ(delta.state, 3.0f);
}

TEST_F(PeriodDeltaTest, ResetClearsTheRunningPeriod) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_fixed_interval(60000);
  delta.set_restore(false);
  delta.setup();

  delta.process_(10.0f);
  delta.process_(14.0f);
  delta.reset();
  EXPECT_FLOAT_EQ(delta.state, 0.0f);
  delta.process_(15.0f);
  EXPECT_FLOAT_EQ(delta.state, 1.0f);
}

TEST_F(PeriodDeltaTest, ClockStartsAndEndsPeriods) {
  this->clock_.epoch = make_utc(2026, 5, 4, 10);
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_period(&this->clock_, PERIOD_DELTA_PERIOD_DAILY);
  delta.set_report(PERIOD_DELTA_REPORT_PREVIOUS);
  delta.set_restore(false);
  delta.setup();

  delta.process_(10.0f);
  delta.process_(13.0f);
  delta.check_period_();
  EXPECT_FALSE(delta.has_state());

  this->clock_.epoch = make_utc(2026, 5, 5, 0, 0, 1);
  delta.check_period_();
  EXPECT_FLOAT_EQ(delta.state, 3.0f);

  // A clock jump over a whole day: the total is not for the day before.
  delta.process_(14.0f);
  this->clock_.epoch = make_utc(2026, 5, 7, 9);
  delta.check_period_();
  EXPECT_TRUE(std::isnan(delta.state));
}

TEST_F(PeriodDeltaTest, CountsSinceBootBeforeTheClockIsValid) {
  TestablePeriodDeltaSensor delta(&this->source_);
  delta.set_period(&this->clock_, PERIOD_DELTA_PERIOD_HOURLY);
  delta.set_restore(false);
  delta.setup();

  delta.process_(10.0f);
  delta.process_(12.0f);
  this->clock_.epoch = make_utc(2026, 5, 4, 10, 30);
  delta.check_period_();
  EXPECT_FLOAT_EQ(delta.state, 2.0f);
}

TEST_F(PeriodDeltaTest, RestoresTheRunningPeriod) {
  this->clock_.epoch = make_utc(2026, 5, 4, 10);
  {
    TestablePeriodDeltaSensor delta(&this->source_);
    delta.set_period(&this->clock_, PERIOD_DELTA_PERIOD_DAILY);
    delta.setup();
    delta.process_(10.0f);
    delta.process_(13.0f);
  }
  // After the reboot the rise while the device was off is counted too.
  this->clock_.epoch = make_utc(2026, 5, 4, 11);
  TestablePeriodDeltaSensor restored(&this->source_);
  restored.set_period(&this->clock_, PERIOD_DELTA_PERIOD_DAILY);
  restored.setup();
  EXPECT_FLOAT_EQ(restored.state, 3.0f);
  restored.process_(15.0f);
  EXPECT_FLOAT_EQ(restored.state, 5.0f);
}

TEST_F(PeriodDeltaTest, RestoresThePreviousPeriodTotal) {
  {
    TestablePeriodDeltaSensor delta(&this->source_);
    delta.set_fixed_interval(60000);
    delta.set_report(PERIOD_DELTA_REPORT_PREVIOUS);
    delta.setup();
    delta.process_(10.0f);
    delta.process_(14.0f);
    delta.end_period_(true);
  }
  TestablePeriodDeltaSensor restored(&this->source_);
  restored.set_fixed_interval(60000);
  restored.set_report(PERIOD_DELTA_REPORT_PREVIOUS);
  restored.setup();
  EXPECT_FLOAT_EQ(restored.state, 4.0f);
}

TEST_F(PeriodDeltaTest, RestoreAfterTheBoundaryEndsThePeriod) {
  this->clock_.epoch = make_utc(2026, 5, 4, 22);
  {
    TestablePeriodDeltaSensor delta(&this->source_);
    delta.set_period(&this->clock_, PERIOD_DELTA_PERIOD_DAILY);
    delta.set_report(PERIOD_DELTA_REPORT_PREVIOUS);
    delta.setup();
    delta.process_(10.0f);
    delta.process_(13.0f);
  }
  this->clock_.epoch = make_utc(2026, 5, 5, 2);
  TestablePeriodDeltaSensor restored(&this->source_);
  restored.set_period(&this->clock_, PERIOD_DELTA_PERIOD_DAILY);
  restored.set_report(PERIOD_DELTA_REPORT_PREVIOUS);
  restored.setup();
  EXPECT_FLOAT_EQ(restored.state, 3.0f);
}

}  // namespace esphome::period_delta::testing
