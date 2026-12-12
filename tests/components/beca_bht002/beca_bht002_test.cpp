#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/beca_bht002/beca_bht002_climate.h"
#include "esphome/components/beca_bht002/schedule_entities.h"
#include "esphome/components/text/text.h"
#include "esphome/components/time/posix_tz.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/components/tuya/tuya.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio_pin.h"
#include "esphome/core/hal.h"

namespace esphome::beca_bht002::testing {
namespace {

constexpr uint8_t DP_POWER = 1;
constexpr uint8_t DP_TARGET = 2;
constexpr uint8_t DP_CURRENT = 3;
constexpr uint8_t DP_MANUAL = 4;
constexpr uint8_t DP_ECO = 5;
constexpr uint8_t DP_SCHEDULE = 101;

// UTC epochs of the week of 2024-06-17 (a Monday); the fixture sets the global timezone to UTC
constexpr time_t MONDAY_0500 = 1718600400;
constexpr time_t TUESDAY_0559 = 1718690340;
constexpr time_t TUESDAY_0600 = 1718690400;
constexpr time_t WEDNESDAY_0759 = 1718783940;
constexpr time_t WEDNESDAY_0800 = 1718784000;
constexpr time_t WEDNESDAY_1200 = 1718798400;
constexpr time_t SATURDAY_1200 = 1719057600;
constexpr time_t SATURDAY_2359 = 1719100740;
constexpr time_t SUNDAY_0001 = 1719100860;
constexpr time_t SUNDAY_1200 = 1719144000;

/// A Tuya hub without a transport: records what the climate sends and lets the test play MCU reports
class FakeTuya : public tuya::Tuya {
 public:
  struct Sent {
    uint8_t id;
    tuya::TuyaDatapointType type;
    std::vector<uint8_t> data;
  };

  void report_bool(uint8_t id, bool value) {
    tuya::TuyaDatapoint datapoint{};
    datapoint.id = id;
    datapoint.type = tuya::TuyaDatapointType::BOOLEAN;
    datapoint.len = 1;
    datapoint.value_bool = value;
    this->handle_datapoint_(datapoint);
  }
  void report_enum(uint8_t id, uint8_t value) {
    tuya::TuyaDatapoint datapoint{};
    datapoint.id = id;
    datapoint.type = tuya::TuyaDatapointType::ENUM;
    datapoint.len = 1;
    datapoint.value_enum = value;
    this->handle_datapoint_(datapoint);
  }
  void report_int(uint8_t id, int value) {
    tuya::TuyaDatapoint datapoint{};
    datapoint.id = id;
    datapoint.type = tuya::TuyaDatapointType::INTEGER;
    datapoint.len = 4;
    datapoint.value_int = value;
    this->handle_datapoint_(datapoint);
  }
  void report_raw(uint8_t id, const std::vector<uint8_t> &value) {
    tuya::TuyaDatapoint datapoint{};
    datapoint.id = id;
    datapoint.type = tuya::TuyaDatapointType::RAW;
    datapoint.len = value.size();
    datapoint.value_raw = value;
    this->handle_datapoint_(datapoint);
  }

  const Sent *last_sent(uint8_t id) const {
    auto it = std::find_if(this->sent.rbegin(), this->sent.rend(), [id](const Sent &cmd) { return cmd.id == id; });
    return it == this->sent.rend() ? nullptr : &*it;
  }

  std::vector<Sent> sent;

 protected:
  void send_datapoint_command(uint8_t datapoint_id, tuya::TuyaDatapointType datapoint_type, const uint8_t *data,
                              size_t len) override {
    this->sent.push_back({datapoint_id, datapoint_type, std::vector<uint8_t>(data, data + len)});
  }
};

class FakeClock : public time::RealTimeClock {
 public:
  time_t timestamp_now() override { return this->now; }
  void update() override {}
  time_t now{0};
};

class RecordingText : public text::Text {
 protected:
  void control(const std::string &value) override {}
};

/// A relay monitor pin the test drives
class FakePin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_INPUT; }
  bool digital_read() override { return this->state; }
  void digital_write(bool value) override {}
  bool state{false};
};

/// One day type of the schedule: minute, hour, temperature in 0.5 °C steps per period
using DaySchedule = std::array<uint8_t, SCHEDULE_DAY_LEN>;

constexpr DaySchedule WORKDAYS{0, 6, 40, 0, 8, 30, 30, 11, 31, 30, 13, 30, 0, 17, 46, 0, 23, 30};
constexpr DaySchedule SATURDAY{0, 7, 42, 0, 9, 32, 0, 12, 32, 0, 14, 32, 0, 18, 44, 0, 22, 32};
constexpr DaySchedule SUNDAY{0, 8, 44, 0, 10, 34, 0, 12, 34, 0, 14, 34, 0, 18, 42, 0, 21, 36};

std::vector<uint8_t> full_schedule() {
  std::vector<uint8_t> schedule;
  schedule.insert(schedule.end(), WORKDAYS.begin(), WORKDAYS.end());
  schedule.insert(schedule.end(), SATURDAY.begin(), SATURDAY.end());
  schedule.insert(schedule.end(), SUNDAY.begin(), SUNDAY.end());
  return schedule;
}

class BecaBHT002Test : public ::testing::Test {
 protected:
  void SetUp() override {
    // Other components' tests may leave another global timezone behind
    this->saved_tz_ = time::get_global_tz();
    time::set_global_tz(time::ParsedTimezone{});
    this->climate_.set_time(&this->clock_);
    this->climate_.set_schedule_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS, &this->workdays_text_);
    this->climate_.set_schedule_time(ScheduleDay::SCHEDULE_DAY_WORKDAYS, 1, &this->workday_2_start_);
    this->climate_.set_schedule_temperature(ScheduleDay::SCHEDULE_DAY_WORKDAYS, 1, &this->workday_2_temperature_);
    this->climate_.setup();
  }

  // setup() leaves a tick interval in the global scheduler; a fresh App drops it before the fixture goes away
  void TearDown() override {
    App.~Application();
    new (&App) Application();
    time::set_global_tz(this->saved_tz_);
  }

  /// Let the climate's one-second tick run
  void tick_() {
    delay(1100);  // NOLINT(runtime/delay) a test waits for the next tick
    App.scheduler.call(millis());
  }

  /// The MCU confirms the last schedule write, as the real one does
  void echo_schedule_() {
    const auto *sent = this->tuya_.last_sent(DP_SCHEDULE);
    ASSERT_NE(sent, nullptr);
    this->tuya_.report_raw(DP_SCHEDULE, sent->data);
  }

  /// A powered thermostat in manual mode at the given temperatures
  void heating_(float current, float target) {
    this->tuya_.report_bool(DP_POWER, true);
    this->tuya_.report_enum(DP_MANUAL, 1);
    this->tuya_.report_int(DP_TARGET, static_cast<int>(target * 2));
    this->tuya_.report_int(DP_CURRENT, static_cast<int>(current * 2));
  }

  void schedule_mode_at_(time_t now) {
    this->clock_.now = now;
    this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
    this->tuya_.report_bool(DP_POWER, true);
    this->tuya_.report_enum(DP_MANUAL, 0);
  }

  time::ParsedTimezone saved_tz_{};
  FakeTuya tuya_;
  FakeClock clock_;
  RecordingText workdays_text_;
  BecaBHT002Climate climate_{&this->tuya_};
  ScheduleTime workday_2_start_{&this->climate_, ScheduleDay::SCHEDULE_DAY_WORKDAYS, 1};
  ScheduleTemperature workday_2_temperature_{&this->climate_, ScheduleDay::SCHEDULE_DAY_WORKDAYS, 1};
};

TEST_F(BecaBHT002Test, ModeFollowsPowerAndManualDatapoints) {
  this->tuya_.report_bool(DP_POWER, false);
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_OFF);

  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_enum(DP_MANUAL, 1);
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_HEAT);

  this->tuya_.report_enum(DP_MANUAL, 0);
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_AUTO);
}

TEST_F(BecaBHT002Test, TemperaturesAreHalfDegreeSteps) {
  this->heating_(21.5f, 23.0f);
  EXPECT_FLOAT_EQ(this->climate_.current_temperature, 21.5f);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 23.0f);
}

TEST_F(BecaBHT002Test, NegativeTemperatureArrivesAsSignedByte) {
  this->tuya_.report_int(DP_CURRENT, 0xFE);
  EXPECT_FLOAT_EQ(this->climate_.current_temperature, -1.0f);
}

TEST_F(BecaBHT002Test, EcoPresetUsesTheFixedEcoTemperature) {
  this->heating_(19.0f, 23.0f);
  this->tuya_.report_bool(DP_ECO, true);
  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_ECO);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 20.0f);

  this->tuya_.report_bool(DP_ECO, false);
  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 23.0f);
}

TEST_F(BecaBHT002Test, ActionMirrorsTheDeadzoneOfTheMcu) {
  this->climate_.set_deadzone(1.0f);
  this->heating_(19.5f, 20.0f);
  // Within the deadzone below target: the relay is still off
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_IDLE);
  this->tuya_.report_int(DP_CURRENT, 38);  // 19.0: a full deadzone below target starts heating
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_HEATING);
  this->tuya_.report_int(DP_CURRENT, 39);  // 19.5: keeps heating up to the target
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_HEATING);
  this->tuya_.report_int(DP_CURRENT, 40);  // 20.0: target reached
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_IDLE);
}

TEST_F(BecaBHT002Test, ScheduleModeTakesTheTargetFromTheActivePeriod) {
  this->schedule_mode_at_(WEDNESDAY_1200);
  // Wednesday 12:00 falls in the workday period starting 11:30 at 15.5 °C
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 15.5f);

  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_int(DP_CURRENT, 40);  // any report re-evaluates the state
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 15.5f) << "period is only re-evaluated on a tick";
}

TEST_F(BecaBHT002Test, ScheduleTargetBeforeTheFirstPeriodComesFromThePreviousDay) {
  this->schedule_mode_at_(MONDAY_0500);
  // Monday 05:00 is before the first workday period; Sunday's last period (21:00, 18.0 °C) still applies
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 18.0f);
}

TEST_F(BecaBHT002Test, MidnightInTheLastPeriodMeansEndOfDay) {
  // Sunday's last period at 00:00 is the end of the day: Sunday 12:00 stays in the 10:00 period,
  // and Monday 05:00 inherits Sunday's last period
  auto schedule = full_schedule();
  schedule[2 * SCHEDULE_DAY_LEN + 5 * SCHEDULE_PERIOD_LEN + 1] = 0;  // hour of Sunday period 6
  this->clock_.now = SUNDAY_1200;
  this->tuya_.report_raw(DP_SCHEDULE, schedule);
  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_enum(DP_MANUAL, 0);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 17.0f);
  this->schedule_mode_at_(MONDAY_0500);
  this->tuya_.report_raw(DP_SCHEDULE, schedule);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 18.0f);
}

TEST_F(BecaBHT002Test, WeekendDaysUseTheirOwnSchedule) {
  this->schedule_mode_at_(SATURDAY_1200);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 16.0f);  // Saturday 12:00 period, 32 steps
  this->schedule_mode_at_(SUNDAY_1200);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 17.0f);  // Sunday 12:00 period, 34 steps
}

TEST_F(BecaBHT002Test, ScheduleTargetIsUnknownWithoutAValidTime) {
  this->clock_.now = 0;  // not a valid time for ESPTime
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 22.5f);
  this->tuya_.report_enum(DP_MANUAL, 0);
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_AUTO);
  EXPECT_TRUE(std::isnan(this->climate_.target_temperature)) << "the MCU does not report the schedule's target";
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_OFF) << "no target, no heating estimate";
  this->tuya_.report_enum(DP_MANUAL, 1);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 22.5f);
}

TEST_F(BecaBHT002Test, ScheduleReportPublishesTheWorkdayText) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  EXPECT_EQ(this->workdays_text_.state, "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.0");
}

TEST_F(BecaBHT002Test, ScheduleTextWritesTheWholeScheduleToTheMcu) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  ASSERT_TRUE(this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_SATURDAY,
                                                   "07:30 21.5; 09:00=16; 12:00 16, 14:00 16.0,18:00 22,22:00 16"));
  const auto *sent = this->tuya_.last_sent(DP_SCHEDULE);
  ASSERT_NE(sent, nullptr);
  EXPECT_EQ(sent->type, tuya::TuyaDatapointType::RAW);
  ASSERT_EQ(sent->data.size(), SCHEDULE_LEN);
  // Workdays and Sunday are unchanged, Saturday carries the new periods
  EXPECT_TRUE(std::equal(WORKDAYS.begin(), WORKDAYS.end(), sent->data.begin()));
  EXPECT_TRUE(std::equal(SUNDAY.begin(), SUNDAY.end(), sent->data.begin() + 2 * SCHEDULE_DAY_LEN));
  const DaySchedule expected{30, 7, 43, 0, 9, 32, 0, 12, 32, 0, 14, 32, 0, 18, 44, 0, 22, 32};
  EXPECT_TRUE(std::equal(expected.begin(), expected.end(), sent->data.begin() + SCHEDULE_DAY_LEN));
}

TEST_F(BecaBHT002Test, ScheduleTextAcceptsMidnightInTheLastPeriod) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  EXPECT_TRUE(this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_SATURDAY,
                                                   "07:00 21, 09:00 16, 12:00 16, 14:00 16, 18:00 22, 00:00 16"));
  EXPECT_NE(this->tuya_.last_sent(DP_SCHEDULE), nullptr);
}

TEST_F(BecaBHT002Test, InvalidScheduleTextsAreRejected) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  const char *invalid[] = {
      "06:00 20.0, 08:00 15.0",                                                    // too few periods
      "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 16:00 15.0",    // out of order
      "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.2",    // not a half degree
      "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 24:00 15.0",    // bad hour
      "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 40.0, 23:00 15.0",    // above the visual maximum
      "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.0 x",  // trailing garbage
      "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 nan",     // strtof accepts nan
      "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 inf",
  };
  for (const char *text : invalid) {
    EXPECT_FALSE(this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS, text)) << text;
  }
  EXPECT_EQ(this->tuya_.last_sent(DP_SCHEDULE), nullptr);
}

TEST_F(BecaBHT002Test, RejectedScheduleTextRepublishesTheOldOne) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->workdays_text_.publish_state("garbage typed by the user");
  EXPECT_FALSE(this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS, "garbage"));
  EXPECT_EQ(this->workdays_text_.state, "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.0");
}

TEST_F(BecaBHT002Test, AcceptedScheduleTextIsShownOnceTheMcuEchoesIt) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  ASSERT_TRUE(this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS,
                                                   "06:00 21, 08:00 15, 11:30 15.5, 13:30 15, 17:00 23, 23:00 15"));
  EXPECT_EQ(this->workdays_text_.state, "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.0")
      << "entities show what the MCU holds";
  this->echo_schedule_();
  EXPECT_EQ(this->workdays_text_.state, "06:00 21.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.0");
}

TEST_F(BecaBHT002Test, UnchangedScheduleReportsAreNotPublishedAgain) {
  int text_updates = 0, time_updates = 0, number_updates = 0;
  this->workdays_text_.add_on_state_callback([&](const std::string &) { text_updates++; });
  this->workday_2_start_.add_on_state_callback([&]() { time_updates++; });
  this->workday_2_temperature_.add_on_state_callback([&](float) { number_updates++; });
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  EXPECT_EQ(text_updates, 1);
  EXPECT_EQ(time_updates, 1);
  EXPECT_EQ(number_updates, 1);
}

TEST_F(BecaBHT002Test, ScheduleReportFillsTheTimeAndTemperatureEntities) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  EXPECT_EQ(this->workday_2_start_.hour, 8);
  EXPECT_EQ(this->workday_2_start_.minute, 0);
  EXPECT_FLOAT_EQ(this->workday_2_temperature_.state, 15.0f);
}

TEST_F(BecaBHT002Test, TimeEntityMovesOnePeriodStart) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->workday_2_start_.make_call().set_time(9, 15, 0).perform();
  const auto *sent = this->tuya_.last_sent(DP_SCHEDULE);
  ASSERT_NE(sent, nullptr);
  ASSERT_EQ(sent->data.size(), SCHEDULE_LEN);
  EXPECT_EQ(sent->data[SCHEDULE_PERIOD_LEN + 0], 15);  // minute
  EXPECT_EQ(sent->data[SCHEDULE_PERIOD_LEN + 1], 9);   // hour
  EXPECT_EQ(sent->data[SCHEDULE_PERIOD_LEN + 2], 30);  // temperature unchanged
  this->echo_schedule_();
  EXPECT_EQ(this->workday_2_start_.hour, 9);
  EXPECT_EQ(this->workday_2_start_.minute, 15);
  EXPECT_EQ(this->workdays_text_.state, "06:00 20.0, 09:15 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.0");
}

TEST_F(BecaBHT002Test, PeriodStartMustStayBetweenItsNeighbours) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  int updates = 0;
  this->workday_2_start_.add_on_state_callback([&]() { updates++; });
  this->workday_2_start_.make_call().set_time(5, 0, 0).perform();   // before period 1 at 06:00
  this->workday_2_start_.make_call().set_time(12, 0, 0).perform();  // after period 3 at 11:30
  EXPECT_EQ(this->tuya_.last_sent(DP_SCHEDULE), nullptr);
  EXPECT_EQ(this->workday_2_start_.hour, 8) << "the old start is published again";
  EXPECT_EQ(updates, 2) << "once per refused edit";
}

TEST_F(BecaBHT002Test, NumberChangesOnePeriodTemperature) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->workday_2_temperature_.make_call().set_value(21.5f).perform();
  const auto *sent = this->tuya_.last_sent(DP_SCHEDULE);
  ASSERT_NE(sent, nullptr);
  ASSERT_EQ(sent->data.size(), SCHEDULE_LEN);
  EXPECT_EQ(sent->data[SCHEDULE_PERIOD_LEN + 2], 43);
  this->echo_schedule_();
  EXPECT_FLOAT_EQ(this->workday_2_temperature_.state, 21.5f);

  int updates = 0;
  this->workday_2_temperature_.add_on_state_callback([&](float) { updates++; });
  this->workday_2_temperature_.make_call().set_value(21.3f).perform();  // not a half degree
  EXPECT_EQ(this->tuya_.last_sent(DP_SCHEDULE), sent) << "nothing new sent";
  EXPECT_FLOAT_EQ(this->workday_2_temperature_.state, 21.5f);
  EXPECT_EQ(updates, 1) << "the confirmed value is published again";
}

TEST_F(BecaBHT002Test, ScheduleTextIsRefusedUntilTheMcuReportedOne) {
  EXPECT_FALSE(this->climate_.set_schedule_day_text(
      ScheduleDay::SCHEDULE_DAY_WORKDAYS, "06:00 20.0, 08:00 15.0, 11:30 15.5, 13:30 15.0, 17:00 23.0, 23:00 15.0"));
  EXPECT_EQ(this->tuya_.last_sent(DP_SCHEDULE), nullptr);
}

TEST_F(BecaBHT002Test, ControlWritesPowerAndManualDatapoints) {
  this->tuya_.report_bool(DP_POWER, false);
  this->tuya_.report_enum(DP_MANUAL, 1);

  this->climate_.make_call().set_mode(climate::CLIMATE_MODE_AUTO).perform();
  const auto *power = this->tuya_.last_sent(DP_POWER);
  ASSERT_NE(power, nullptr);
  EXPECT_EQ(power->data, std::vector<uint8_t>{1});
  const auto *manual = this->tuya_.last_sent(DP_MANUAL);
  ASSERT_NE(manual, nullptr);
  EXPECT_EQ(manual->type, tuya::TuyaDatapointType::ENUM) << "answers in the type the MCU reported";
  EXPECT_EQ(manual->data, std::vector<uint8_t>{0});

  // Off is sent even though the MCU has not echoed the power on yet
  this->climate_.make_call().set_mode(climate::CLIMATE_MODE_OFF).perform();
  power = this->tuya_.last_sent(DP_POWER);
  ASSERT_NE(power, nullptr);
  EXPECT_EQ(power->data, std::vector<uint8_t>{0});
}

TEST_F(BecaBHT002Test, ModeInTheSameCallDecidesOverTheTarget) {
  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_enum(DP_MANUAL, 1);
  this->climate_.make_call().set_mode(climate::CLIMATE_MODE_AUTO).set_target_temperature(21.5f).perform();
  const auto *manual = this->tuya_.last_sent(DP_MANUAL);
  ASSERT_NE(manual, nullptr);
  EXPECT_EQ(manual->data, std::vector<uint8_t>{0}) << "schedule mode, with the new manual target stored";
  const auto *target = this->tuya_.last_sent(DP_TARGET);
  ASSERT_NE(target, nullptr);
  EXPECT_EQ(target->data, (std::vector<uint8_t>{0, 0, 0, 43}));
}

TEST_F(BecaBHT002Test, TargetTemperatureOutsideTheThermostatRangeIsRejected) {
  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_enum(DP_MANUAL, 0);
  for (float target : {-5.0f, 40.0f, INFINITY}) {
    this->climate_.make_call().set_target_temperature(target).perform();
  }
  EXPECT_EQ(this->tuya_.last_sent(DP_TARGET), nullptr);
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "a rejected target does not end schedule mode";
}

TEST_F(BecaBHT002Test, NewTargetTemperatureEndsScheduleMode) {
  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_enum(DP_MANUAL, 0);
  this->climate_.make_call().set_target_temperature(21.5f).perform();
  const auto *manual = this->tuya_.last_sent(DP_MANUAL);
  ASSERT_NE(manual, nullptr);
  EXPECT_EQ(manual->data, std::vector<uint8_t>{1});
  const auto *target = this->tuya_.last_sent(DP_TARGET);
  ASSERT_NE(target, nullptr);
  EXPECT_EQ(target->type, tuya::TuyaDatapointType::INTEGER);
  EXPECT_EQ(target->data, (std::vector<uint8_t>{0, 0, 0, 43}));
}

TEST_F(BecaBHT002Test, ControlWritesEcoInTheTypeTheMcuUses) {
  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_enum(DP_MANUAL, 1);
  this->tuya_.report_bool(DP_ECO, false);
  this->climate_.make_call().set_preset(climate::CLIMATE_PRESET_ECO).perform();
  const auto *eco = this->tuya_.last_sent(DP_ECO);
  ASSERT_NE(eco, nullptr);
  EXPECT_EQ(eco->type, tuya::TuyaDatapointType::BOOLEAN);
  EXPECT_EQ(eco->data, std::vector<uint8_t>{1});
}

TEST_F(BecaBHT002Test, ControlBeforeTheFirstMcuReportIsIgnored) {
  // The datapoint types are only known from the MCU's first report; a write in the wrong type would be refused
  this->climate_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_target_temperature(21.0f).perform();
  EXPECT_TRUE(this->tuya_.sent.empty());
  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_bool(DP_MANUAL, false);
  this->climate_.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  const auto *manual = this->tuya_.last_sent(DP_MANUAL);
  ASSERT_NE(manual, nullptr);
  EXPECT_EQ(manual->type, tuya::TuyaDatapointType::BOOLEAN);
}

TEST_F(BecaBHT002Test, TickFollowsTheClockIntoTheNextPeriod) {
  this->schedule_mode_at_(WEDNESDAY_0759);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 20.0f);  // 06:00 period, 40 steps
  this->clock_.now = WEDNESDAY_0800;
  this->tick_();
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 15.0f);  // 08:00 period, 30 steps
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "nothing to switch back without the option";
}

TEST_F(BecaBHT002Test, SwitchBackEndsAManualOverrideAtTheNextPeriod) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->clock_.now = WEDNESDAY_0800;
  this->tick_();
  const auto *manual = this->tuya_.last_sent(DP_MANUAL);
  ASSERT_NE(manual, nullptr);
  EXPECT_EQ(manual->data, std::vector<uint8_t>{0});
}

TEST_F(BecaBHT002Test, SwitchBackLeavesAnOverrideAloneWhileOffOrBeforeTheFirstPeriod) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = 0;  // no valid time yet
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->clock_.now = WEDNESDAY_0800;
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the first known period is not a period change";
  this->tuya_.report_bool(DP_POWER, false);
  this->clock_.now = WEDNESDAY_1200;
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "a thermostat that is off keeps its mode";
}

TEST_F(BecaBHT002Test, ScheduleReportAtAPeriodBoundaryAlsoEndsTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->clock_.now = WEDNESDAY_0800;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());  // arrives before the tick
  const auto *manual = this->tuya_.last_sent(DP_MANUAL);
  ASSERT_NE(manual, nullptr);
  EXPECT_EQ(manual->data, std::vector<uint8_t>{0});
  this->tick_();
  EXPECT_EQ(this->tuya_.sent.size(), 1u) << "the tick does not send it again";
}

TEST_F(BecaBHT002Test, ScheduleEditThatMovesTheActivePeriodDoesNotEndTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_1200;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  // The MCU echoes an edit that moves the active 11:30 period to 12:30, so an earlier period is active now
  auto moved = full_schedule();
  moved[2 * SCHEDULE_PERIOD_LEN + 1] = 12;
  moved[2 * SCHEDULE_PERIOD_LEN + 0] = 30;
  this->tuya_.report_raw(DP_SCHEDULE, moved);
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "no period boundary has passed";
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr);
}

TEST_F(BecaBHT002Test, OverrideBegunRightAfterABoundaryLastsUntilTheNextOne) {
  this->climate_.set_switch_back_to_schedule(true);
  this->schedule_mode_at_(WEDNESDAY_0759);
  this->clock_.now = WEDNESDAY_0800;
  this->tuya_.report_enum(DP_MANUAL, 1);  // the override begins before the tick has seen the new period
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the boundary passed before the override began";
  this->clock_.now = WEDNESDAY_1200;
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the next boundary ends it";
}

TEST_F(BecaBHT002Test, PresetBeforeTheEcoReportIsIgnored) {
  this->tuya_.report_bool(DP_POWER, true);
  this->tuya_.report_enum(DP_MANUAL, 1);
  this->climate_.make_call().set_preset(climate::CLIMATE_PRESET_ECO).set_mode(climate::CLIMATE_MODE_OFF).perform();
  EXPECT_EQ(this->tuya_.last_sent(DP_ECO), nullptr) << "the eco datapoint type is not known yet";
  ASSERT_NE(this->tuya_.last_sent(DP_POWER), nullptr) << "the mode in the same call is still sent";
  EXPECT_EQ(this->tuya_.last_sent(DP_POWER)->data, std::vector<uint8_t>{0});
  this->tuya_.report_enum(DP_ECO, 0);
  this->climate_.make_call().set_preset(climate::CLIMATE_PRESET_ECO).perform();
  const auto *eco = this->tuya_.last_sent(DP_ECO);
  ASSERT_NE(eco, nullptr);
  EXPECT_EQ(eco->type, tuya::TuyaDatapointType::ENUM);
}

TEST_F(BecaBHT002Test, PartialTimeCallsBuildOnThePendingEdit) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->workday_2_start_.make_call().set_hour(9).perform();     // 08:00 -> 09:00, no echo yet
  this->workday_2_start_.make_call().set_minute(15).perform();  // must give 09:15, not 08:15
  const auto *sent = this->tuya_.last_sent(DP_SCHEDULE);
  ASSERT_NE(sent, nullptr);
  EXPECT_EQ(sent->data[SCHEDULE_PERIOD_LEN + 1], 9);
  EXPECT_EQ(sent->data[SCHEDULE_PERIOD_LEN + 0], 15);
}

TEST_F(BecaBHT002Test, RepeatedManualReportDoesNotHideTheBoundary) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->clock_.now = WEDNESDAY_0800;
  this->tuya_.report_enum(DP_MANUAL, 1);  // the MCU repeats its state before the tick
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the override began before the boundary";
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL)->data, std::vector<uint8_t>{0});
}

TEST_F(BecaBHT002Test, ExplicitManualRequestRightAfterABoundaryStartsANewOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);  // manual mode since before the boundary
  this->clock_.now = WEDNESDAY_0800;
  this->climate_.make_call().set_target_temperature(21.0f).perform();  // before the tick saw 08:00
  this->tuya_.report_enum(DP_MANUAL, 1);
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr);
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL)->data, std::vector<uint8_t>{1}) << "the new target is not undone";
}

TEST_F(BecaBHT002Test, TargetChangedOnTheThermostatRightAfterABoundaryStartsANewOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->clock_.now = WEDNESDAY_0800;
  this->tuya_.report_int(DP_TARGET, 42);  // the user turned the target to 21 °C on the thermostat
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the override began in the new period";
  this->clock_.now = WEDNESDAY_1200;
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr) << "and ends at the next boundary";
}

TEST_F(BecaBHT002Test, ScheduleReportAfterAClockSetBackwardsDoesNotEndTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->schedule_mode_at_(WEDNESDAY_0800);
  this->tick_();
  this->tuya_.report_enum(DP_MANUAL, 1);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());  // a report before the tick saw the corrected clock
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "no period boundary has passed";
}

TEST_F(BecaBHT002Test, PowerOnRightAfterABoundaryKeepsTheOverrideUntilTheNextOne) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->tuya_.report_bool(DP_POWER, false);  // off over night, manual mode kept
  this->clock_.now = WEDNESDAY_0800;
  this->tuya_.report_bool(DP_POWER, true);  // switched on before the tick saw 08:00
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the override began in the new period";
}

TEST_F(BecaBHT002Test, ClockSetBackAcrossTheWeekWrapDoesNotEndTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  auto schedule = full_schedule();
  schedule[2 * SCHEDULE_DAY_LEN + 1] = 0;  // Sunday's first period starts at 00:00
  this->clock_.now = SUNDAY_0001;
  this->tuya_.report_raw(DP_SCHEDULE, schedule);
  this->heating_(19.0f, 23.0f);
  this->tick_();
  this->clock_.now = SATURDAY_2359;
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "a clock set back two minutes crosses no boundary";
}

TEST_F(BecaBHT002Test, ABoundaryIntoTheSameSlotOfTheNextDayEndsTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  auto schedule = full_schedule();
  for (uint8_t i = 0; i < SCHEDULE_PERIODS; i++) {  // every workday period starts at 06:00
    schedule[i * SCHEDULE_PERIOD_LEN] = 0;
    schedule[i * SCHEDULE_PERIOD_LEN + 1] = 6;
  }
  this->clock_.now = TUESDAY_0559;
  this->tuya_.report_raw(DP_SCHEDULE, schedule);
  this->heating_(19.0f, 23.0f);
  this->tick_();
  this->clock_.now = TUESDAY_0600;
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr) << "Tuesday's 06:00 is a new period, not Monday's";
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL)->data, std::vector<uint8_t>{0});
}

TEST_F(BecaBHT002Test, ClockSetBackAfterADirectLookupDoesNotEndTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0800;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);  // the manual report looks the period up, no tick yet
  this->clock_.now = WEDNESDAY_0759;
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the baseline is the lookup, not an older tick";
}

TEST_F(BecaBHT002Test, EnablingSwitchBackRightAfterABoundaryKeepsTheOverrideUntilTheNextOne) {
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->tick_();
  this->clock_.now = WEDNESDAY_0800;
  this->climate_.set_switch_back_to_schedule(true);  // enabled before the tick saw 08:00
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the override is kept until the next boundary";
  this->clock_.now = WEDNESDAY_1200;
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr);
}

TEST_F(BecaBHT002Test, RepeatedEnableOfSwitchBackDoesNotExtendTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->clock_.now = WEDNESDAY_0759;
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->heating_(19.0f, 23.0f);
  this->tick_();
  this->clock_.now = WEDNESDAY_0800;
  this->climate_.set_switch_back_to_schedule(true);  // repeated, before the tick saw 08:00
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr) << "the boundary still ends the override";
}

TEST_F(BecaBHT002Test, ClockSetBackwardsMovesTheScheduleTarget) {
  this->schedule_mode_at_(WEDNESDAY_0800);
  this->tick_();
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 15.0f);  // 08:00 period
  this->clock_.now = WEDNESDAY_0759;
  this->tick_();
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 20.0f) << "the 06:00 period is active again";
}

TEST_F(BecaBHT002Test, ClockSetBackwardsDoesNotEndTheOverride) {
  this->climate_.set_switch_back_to_schedule(true);
  this->schedule_mode_at_(WEDNESDAY_0800);
  this->tick_();
  this->tuya_.report_enum(DP_MANUAL, 1);
  this->clock_.now = WEDNESDAY_0759;  // a time correction moves the clock back across the 08:00 start
  this->tick_();
  EXPECT_EQ(this->tuya_.last_sent(DP_MANUAL), nullptr) << "no period boundary has passed";
  this->clock_.now = WEDNESDAY_1200;
  this->tick_();
  ASSERT_NE(this->tuya_.last_sent(DP_MANUAL), nullptr) << "a boundary the clock then passes forwards ends it";
}

TEST_F(BecaBHT002Test, UnchangedReportsAreNotPublishedAgain) {
  int publishes = 0;
  this->climate_.add_on_state_callback([&](climate::Climate &) { publishes++; });
  this->heating_(19.0f, 23.0f);
  const int after_setup = publishes;
  this->tuya_.report_int(DP_CURRENT, 38);  // the same temperature again
  this->tuya_.report_enum(DP_MANUAL, 1);
  EXPECT_EQ(publishes, after_setup);
  this->tuya_.report_int(DP_CURRENT, 40);
  EXPECT_EQ(publishes, after_setup + 1);
}

TEST_F(BecaBHT002Test, RefusedEditRetriedFromItsOwnCallbackDoesNotRecurse) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  int callbacks = 0;
  this->workdays_text_.add_on_state_callback([&](const std::string &) {
    callbacks++;
    if (callbacks < 100)  // an automation that insists on an invalid schedule
      this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS, "bad");
  });
  EXPECT_FALSE(this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS, "bad"));
  EXPECT_EQ(callbacks, 1) << "the confirmed value is republished once, the retry inside the callback is not";
}

TEST_F(BecaBHT002Test, UnechoedEditIsDroppedAfterTheTimeout) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS,
                                       "06:00 20.0, 08:00 15.0, 11:30 22.0, 13:30 15.0, 17:00 23.0, 23:00 15.0");
  delay(5100);  // NOLINT(runtime/delay) a test waits for the echo timeout the MCU never answered
  App.scheduler.call(millis());
  this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_SATURDAY,
                                       "07:00 20.0, 09:00 15.0, 11:30 22.0, 13:30 15.0, 17:00 23.0, 23:00 15.0");
  const auto *sent = this->tuya_.last_sent(DP_SCHEDULE);
  ASSERT_NE(sent, nullptr);
  EXPECT_EQ(sent->data[SCHEDULE_DAY_LEN + 2], 40) << "the saturday edit is sent";
  EXPECT_EQ(sent->data[SCHEDULE_PERIOD_LEN * 2 + 2], 31) << "the lost workday edit (44 steps) does not ride along";
}

TEST_F(BecaBHT002Test, PendingEditDoesNotChangeTheTargetBeforeTheEcho) {
  this->schedule_mode_at_(WEDNESDAY_1200);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 15.5f);
  this->climate_.set_schedule_day_text(ScheduleDay::SCHEDULE_DAY_WORKDAYS,
                                       "06:00 20.0, 08:00 15.0, 11:30 22.0, 13:30 15.0, 17:00 23.0, 23:00 15.0");
  this->tuya_.report_int(DP_CURRENT, 40);  // any report before the echo
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 15.5f) << "the MCU has not confirmed the edit";
  this->echo_schedule_();
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 22.0f);
}

TEST_F(BecaBHT002Test, RefusedEditShowsTheConfirmedValueNotAPendingOne) {
  this->tuya_.report_raw(DP_SCHEDULE, full_schedule());
  this->workday_2_temperature_.make_call().set_value(16.0f).perform();  // pending, no echo
  this->workday_2_temperature_.make_call().set_value(6.3f).perform();   // refused
  EXPECT_FLOAT_EQ(this->workday_2_temperature_.state, 15.0f);
  this->echo_schedule_();
  EXPECT_FLOAT_EQ(this->workday_2_temperature_.state, 16.0f) << "the pending edit still reached the MCU";
}

class BecaBHT002PinTest : public BecaBHT002Test {
 protected:
  void SetUp() override {
    this->climate_.set_heating_state_pin(&this->pin_);
    BecaBHT002Test::SetUp();
  }
  FakePin pin_;
};

TEST_F(BecaBHT002PinTest, RelayPinDrivesTheAction) {
  this->heating_(15.0f, 25.0f);  // the estimate would say heating
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_IDLE);
  this->pin_.state = true;
  this->tick_();
  EXPECT_EQ(this->climate_.action, climate::CLIMATE_ACTION_HEATING);
}

}  // namespace
}  // namespace esphome::beca_bht002::testing
