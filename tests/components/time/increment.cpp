// Year roll-over in ESPTime::increment_second() and increment_day(): 2100 is a common year, 2000 and 2024 are leap
// years, so the day of the year must wrap after 365 or 366 days accordingly.

#include <gtest/gtest.h>
#include "esphome/core/time.h"

namespace esphome::testing {

static ESPTime last_day_of(uint16_t year, uint16_t day_of_year) {
  ESPTime t{};
  t.second = 59;
  t.minute = 59;
  t.hour = 23;
  t.day_of_week = 5;
  t.day_of_month = 31;
  t.day_of_year = day_of_year;
  t.month = 12;
  t.year = year;
  return t;
}

static void expect_new_year(const ESPTime &t, uint16_t year) {
  EXPECT_EQ(t.year, year);
  EXPECT_EQ(t.month, 1);
  EXPECT_EQ(t.day_of_month, 1);
  EXPECT_EQ(t.day_of_year, 1);
}

TEST(ESPTimeIncrement, DayRollsOverCommonCenturyYear) {
  ESPTime t = last_day_of(2100, 365);
  t.increment_day();
  expect_new_year(t, 2101);
}

TEST(ESPTimeIncrement, SecondRollsOverCommonCenturyYear) {
  ESPTime t = last_day_of(2100, 365);
  t.increment_second();
  expect_new_year(t, 2101);
  EXPECT_EQ(t.hour, 0);
  EXPECT_EQ(t.minute, 0);
  EXPECT_EQ(t.second, 0);
}

TEST(ESPTimeIncrement, DayRollsOverLeapYears) {
  ESPTime t = last_day_of(2000, 366);
  t.increment_day();
  expect_new_year(t, 2001);
  t = last_day_of(2024, 366);
  t.increment_day();
  expect_new_year(t, 2025);
}

TEST(ESPTimeIncrement, DayStaysInLeapYearOnDay365) {
  ESPTime t = last_day_of(2024, 365);
  t.day_of_month = 30;
  t.increment_day();
  EXPECT_EQ(t.year, 2024);
  EXPECT_EQ(t.day_of_year, 366);
  EXPECT_EQ(t.day_of_month, 31);
}

// End of February moves to March 1 in a common year, but to February 29 in a leap year, through both entry points
struct FebruaryCase {
  uint16_t year;
  uint8_t next_month;
  uint8_t next_day_of_month;
};

static ESPTime last_hour_of_feb_28(uint16_t year) {
  ESPTime t{};
  t.second = 59;
  t.minute = 59;
  t.hour = 23;
  t.day_of_week = 7;
  t.day_of_month = 28;
  t.day_of_year = 59;
  t.month = 2;
  t.year = year;
  t.timestamp = 1000;
  return t;
}

TEST(ESPTimeIncrement, MonthAndWeekdayRollOver) {
  for (const FebruaryCase &c : {FebruaryCase{2023, 3, 1}, FebruaryCase{2024, 2, 29}}) {
    ESPTime by_day = last_hour_of_feb_28(c.year);
    by_day.increment_day();
    ESPTime by_second = last_hour_of_feb_28(c.year);
    by_second.increment_second();
    for (const ESPTime &t : {by_day, by_second}) {
      EXPECT_EQ(t.month, c.next_month) << c.year;
      EXPECT_EQ(t.day_of_month, c.next_day_of_month) << c.year;
      EXPECT_EQ(t.day_of_year, 60) << c.year;
      EXPECT_EQ(t.day_of_week, 1) << c.year;
      EXPECT_EQ(t.year, c.year);
    }
    EXPECT_EQ(by_day.timestamp, 1000 + 86400);
    EXPECT_EQ(by_second.timestamp, 1001);
  }
}

TEST(ESPTimeIncrement, SecondWithoutHourRollOverKeepsDate) {
  ESPTime t = last_hour_of_feb_28(2023);
  t.minute = 58;
  t.increment_second();
  EXPECT_EQ(t.second, 0);
  EXPECT_EQ(t.minute, 59);
  EXPECT_EQ(t.hour, 23);
  EXPECT_EQ(t.day_of_month, 28);
  EXPECT_EQ(t.day_of_week, 7);
  EXPECT_EQ(t.day_of_year, 59);
}

}  // namespace esphome::testing
