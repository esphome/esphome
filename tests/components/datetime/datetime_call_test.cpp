#include <gtest/gtest.h>

#include <string>

#include "esphome/components/datetime/date_entity.h"
#include "esphome/components/datetime/datetime_entity.h"
#include "esphome/components/datetime/time_entity.h"

namespace esphome::datetime::testing {

// Applies every field a call sets, as an optimistic template entity does, and counts control() calls.
class TestDate final : public DateEntity {
 public:
  TestDate(uint16_t year, uint8_t month, uint8_t day) {
    this->year_ = year;
    this->month_ = month;
    this->day_ = day;
  }
  int controls{0};

 protected:
  void control(const DateCall &call) override {
    ++this->controls;
    this->year_ = call.get_year().value_or(this->year_);
    this->month_ = call.get_month().value_or(this->month_);
    this->day_ = call.get_day().value_or(this->day_);
  }
};

class TestTime final : public TimeEntity {
 public:
  TestTime(uint8_t hour, uint8_t minute, uint8_t second) {
    this->hour_ = hour;
    this->minute_ = minute;
    this->second_ = second;
  }
  int controls{0};

 protected:
  void control(const TimeCall &call) override {
    ++this->controls;
    this->hour_ = call.get_hour().value_or(this->hour_);
    this->minute_ = call.get_minute().value_or(this->minute_);
    this->second_ = call.get_second().value_or(this->second_);
  }
};

class TestDateTime final : public DateTimeEntity {
 public:
  TestDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute, uint8_t second) {
    this->year_ = year;
    this->month_ = month;
    this->day_ = day;
    this->hour_ = hour;
    this->minute_ = minute;
    this->second_ = second;
  }
  int controls{0};

 protected:
  void control(const DateTimeCall &call) override {
    ++this->controls;
    this->year_ = call.get_year().value_or(this->year_);
    this->month_ = call.get_month().value_or(this->month_);
    this->day_ = call.get_day().value_or(this->day_);
    this->hour_ = call.get_hour().value_or(this->hour_);
    this->minute_ = call.get_minute().value_or(this->minute_);
    this->second_ = call.get_second().value_or(this->second_);
  }
};

// Every case starts from 2026-01-03 12:34:56.

class DateRejectTest : public ::testing::TestWithParam<std::string> {};

TEST_P(DateRejectTest, RejectsWholeCall) {
  TestDate date(2026, 1, 3);
  date.make_call().set_date(GetParam()).perform();
  EXPECT_EQ(date.controls, 0);
  EXPECT_EQ(date.year, 2026);
  EXPECT_EQ(date.month, 1);
  EXPECT_EQ(date.day, 3);
}

INSTANTIATE_TEST_SUITE_P(InvalidOrUnparseable, DateRejectTest,
                         ::testing::Values("2026-02-30", "2026-02-00", "2026-13-01", "1969-02-01", "2026-02-xx",
                                           "garbage"));

TEST(DateCallTest, RejectsDayInvalidForTheEntityMonth) {
  TestDate date(2026, 2, 3);
  date.make_call().set_day(30).perform();
  EXPECT_EQ(date.controls, 0);
  EXPECT_EQ(date.day, 3);
}

TEST(DateCallTest, ValidPartialCallApplies) {
  TestDate date(2026, 1, 3);
  date.make_call().set_month(2).perform();
  EXPECT_EQ(date.controls, 1);
  EXPECT_EQ(date.year, 2026);
  EXPECT_EQ(date.month, 2);
  EXPECT_EQ(date.day, 3);
}

TEST(DateCallTest, ValidStringApplies) {
  TestDate date(2026, 1, 3);
  date.make_call().set_date("2028-02-29").perform();
  EXPECT_EQ(date.controls, 1);
  EXPECT_EQ(date.year, 2028);
  EXPECT_EQ(date.month, 2);
  EXPECT_EQ(date.day, 29);
}

class TimeRejectTest : public ::testing::TestWithParam<std::string> {};

TEST_P(TimeRejectTest, RejectsWholeCall) {
  TestTime time(12, 34, 56);
  time.make_call().set_time(GetParam()).perform();
  EXPECT_EQ(time.controls, 0);
  EXPECT_EQ(time.hour, 12);
  EXPECT_EQ(time.minute, 34);
  EXPECT_EQ(time.second, 56);
}

INSTANTIATE_TEST_SUITE_P(InvalidOrUnparseable, TimeRejectTest,
                         ::testing::Values("25:30:00", "10:60:00", "10:30:60", "1x:30", "garbage"));

TEST(TimeCallTest, ValidPartialCallApplies) {
  TestTime time(12, 34, 56);
  time.make_call().set_minute(0).perform();
  EXPECT_EQ(time.controls, 1);
  EXPECT_EQ(time.hour, 12);
  EXPECT_EQ(time.minute, 0);
  EXPECT_EQ(time.second, 56);
}

TEST(TimeCallTest, ValidStringApplies) {
  TestTime time(12, 34, 56);
  time.make_call().set_time("07:05").perform();
  EXPECT_EQ(time.controls, 1);
  EXPECT_EQ(time.hour, 7);
  EXPECT_EQ(time.minute, 5);
  EXPECT_EQ(time.second, 0);
}

class DateTimeRejectTest : public ::testing::TestWithParam<std::string> {};

TEST_P(DateTimeRejectTest, RejectsWholeCall) {
  TestDateTime datetime(2026, 1, 3, 12, 34, 56);
  datetime.make_call().set_datetime(GetParam()).perform();
  EXPECT_EQ(datetime.controls, 0);
  EXPECT_EQ(datetime.year, 2026);
  EXPECT_EQ(datetime.month, 1);
  EXPECT_EQ(datetime.day, 3);
  EXPECT_EQ(datetime.hour, 12);
  EXPECT_EQ(datetime.minute, 34);
  EXPECT_EQ(datetime.second, 56);
}

INSTANTIATE_TEST_SUITE_P(InvalidOrUnparseable, DateTimeRejectTest,
                         ::testing::Values("2026-02-30 10:00:00", "2026-02-00 10:00:00", "2026-02-01 24:00:00",
                                           "2026-02-01 10:00:61", "2026-02-01 1x:00", "garbage"));

TEST(DateTimeCallTest, ValidPartialCallApplies) {
  TestDateTime datetime(2026, 1, 3, 12, 34, 56);
  datetime.make_call().set_hour(8).perform();
  EXPECT_EQ(datetime.controls, 1);
  EXPECT_EQ(datetime.day, 3);
  EXPECT_EQ(datetime.hour, 8);
  EXPECT_EQ(datetime.minute, 34);
}

TEST(DateTimeCallTest, ValidStringApplies) {
  TestDateTime datetime(2026, 1, 3, 12, 34, 56);
  datetime.make_call().set_datetime("2026-02-28 23:59:59").perform();
  EXPECT_EQ(datetime.controls, 1);
  EXPECT_EQ(datetime.month, 2);
  EXPECT_EQ(datetime.day, 28);
  EXPECT_EQ(datetime.hour, 23);
  EXPECT_EQ(datetime.second, 59);
}

}  // namespace esphome::datetime::testing
