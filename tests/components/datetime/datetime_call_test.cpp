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

struct Fields {
  optional<uint16_t> year;
  optional<uint8_t> month, day, hour, minute, second;
  bool operator==(const Fields &) const = default;
};

static Fields fields_of(const DateTimeCall &call) {
  return {call.get_year(), call.get_month(), call.get_day(), call.get_hour(), call.get_minute(), call.get_second()};
}

// Also records the fields of the last call that reached control()
class TestDateTime final : public DateTimeEntity {
 public:
  explicit TestDateTime(uint16_t year = 0, uint8_t month = 0, uint8_t day = 0, uint8_t hour = 0, uint8_t minute = 0,
                        uint8_t second = 0) {
    this->year_ = year;
    this->month_ = month;
    this->day_ = day;
    this->hour_ = hour;
    this->minute_ = minute;
    this->second_ = second;
  }
  int controls{0};
  Fields got;

 protected:
  void control(const DateTimeCall &call) override {
    ++this->controls;
    this->got = fields_of(call);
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

TEST(DateTimeCall, SetFieldsReachControl) {
  TestDateTime entity;
  entity.make_call().set_datetime(2026, 11, 28, 0, 0, 59).perform();
  EXPECT_EQ(entity.got, (Fields{2026, 11, 28, 0, 0, 59}));  // 0 is a value, not "unset"
}

TEST(DateTimeCall, UnsetFieldsStayUnset) {
  TestDateTime entity;
  entity.make_call().set_hour(7).perform();
  EXPECT_EQ(entity.got, (Fields{{}, {}, {}, 7, {}, {}}));
}

struct SingleSetter {
  void (*set)(DateTimeCall &call);
  Fields want;
};

class DateTimeCallSingleSetter : public ::testing::TestWithParam<SingleSetter> {};

// Each setter marks only its own field, for zero and for the type's maximum (checked before validation)
TEST_P(DateTimeCallSingleSetter, SetsOnlyItsField) {
  TestDateTime entity;
  auto call = entity.make_call();
  GetParam().set(call);
  EXPECT_EQ(fields_of(call), GetParam().want);
}

INSTANTIATE_TEST_SUITE_P(
    Cases, DateTimeCallSingleSetter,
    ::testing::Values(SingleSetter{[](DateTimeCall &c) { c.set_year(0); }, {0, {}, {}, {}, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_year(65535); }, {65535, {}, {}, {}, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_month(0); }, {{}, 0, {}, {}, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_month(255); }, {{}, 255, {}, {}, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_day(0); }, {{}, {}, 0, {}, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_day(255); }, {{}, {}, 255, {}, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_hour(0); }, {{}, {}, {}, 0, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_hour(255); }, {{}, {}, {}, 255, {}, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_minute(0); }, {{}, {}, {}, {}, 0, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_minute(255); }, {{}, {}, {}, {}, 255, {}}},
                      SingleSetter{[](DateTimeCall &c) { c.set_second(0); }, {{}, {}, {}, {}, {}, 0}},
                      SingleSetter{[](DateTimeCall &c) { c.set_second(255); }, {{}, {}, {}, {}, {}, 255}}));

// 255 and 65535 are ordinary values: set, then rejected by validation like any other out-of-range value
TEST(DateTimeCall, MaxValuesAreSet) {
  TestDateTime entity;
  auto call = entity.make_call();
  call.set_datetime(65535, 255, 255, 255, 255, 255);
  EXPECT_EQ(fields_of(call), (Fields{65535, 255, 255, 255, 255, 255}));
}

struct Rejection {
  uint16_t year;
  uint8_t month, day, hour, minute, second;
};

class DateTimeCallRejection : public ::testing::TestWithParam<Rejection> {};

TEST_P(DateTimeCallRejection, RejectsTheWholeCall) {
  const auto &p = GetParam();
  TestDateTime entity;
  entity.make_call().set_datetime(p.year, p.month, p.day, p.hour, p.minute, p.second).perform();
  EXPECT_EQ(entity.controls, 0);
}

INSTANTIATE_TEST_SUITE_P(Cases, DateTimeCallRejection,
                         ::testing::Values(Rejection{1969, 11, 28, 1, 2, 3}, Rejection{65535, 11, 28, 1, 2, 3},
                                           Rejection{2026, 13, 1, 1, 2, 3}, Rejection{2026, 255, 28, 1, 2, 3},
                                           Rejection{2026, 2, 30, 1, 2, 3}, Rejection{2026, 2, 0, 1, 2, 3},
                                           Rejection{2026, 2, 1, 24, 0, 0}, Rejection{2026, 2, 1, 0, 60, 0},
                                           Rejection{2026, 2, 1, 0, 0, 60}));

struct PartialDate {
  uint16_t parent_year;
  uint8_t parent_month;
  optional<uint16_t> year;
  optional<uint8_t> month;
  uint8_t day;
  optional<uint8_t> want_day;
};

class DateTimeCallPartialDate : public ::testing::TestWithParam<PartialDate> {};

// A day without its year or month is checked against the entity's current date, and the call is rejected when that
// is unset (0)
TEST_P(DateTimeCallPartialDate, ValidatesDayAgainstTheCurrentDate) {
  const auto &p = GetParam();
  TestDateTime entity(p.parent_year, p.parent_month);
  auto call = entity.make_call();
  if (p.year.has_value())
    call.set_year(*p.year);
  if (p.month.has_value())
    call.set_month(*p.month);
  call.set_day(p.day).perform();
  EXPECT_EQ(entity.controls, p.want_day.has_value() ? 1 : 0);
  EXPECT_EQ(entity.got.day, p.want_day);
}

INSTANTIATE_TEST_SUITE_P(Cases, DateTimeCallPartialDate,
                         ::testing::Values(
                             // No month anywhere, or no year anywhere: the call is rejected
                             PartialDate{0, 0, {}, {}, 15, {}}, PartialDate{2026, 0, {}, {}, 15, {}},
                             PartialDate{0, 2, {}, {}, 15, {}}, PartialDate{2026, 0, 2026, {}, 15, {}},
                             PartialDate{0, 2, {}, 2, 15, {}},
                             // The current year and month fill in what the call leaves out
                             PartialDate{2026, 2, {}, {}, 28, 28}, PartialDate{2026, 2, {}, {}, 30, {}},
                             PartialDate{2026, 0, {}, 2, 28, 28}, PartialDate{2026, 0, {}, 2, 29, {}},
                             PartialDate{0, 2, 2024, {}, 29, 29}));

}  // namespace esphome::datetime::testing
