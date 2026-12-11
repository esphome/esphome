#pragma once

#include <gtest/gtest.h>

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>

#include "esphome/components/period_delta/period_delta_sensor.h"
#include "esphome/components/time/posix_tz.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/application.h"
#include "esphome/core/time.h"
#ifdef USE_HOST
#include "esphome/components/host/preferences.h"
#endif

namespace esphome::period_delta::testing {

class TestablePeriodDeltaSensor : public PeriodDeltaSensor {
 public:
  using PeriodDeltaSensor::check_period_;
  using PeriodDeltaSensor::end_period_;
  using PeriodDeltaSensor::PeriodDeltaSensor;
  using PeriodDeltaSensor::process_;
};

class FakeClock : public time::RealTimeClock {
 public:
  time_t timestamp_now() override { return this->epoch; }
  void update() override {}
  time_t epoch{0};
};

inline time_t make_utc(uint16_t year, uint8_t month, uint8_t day, uint8_t hour = 0, uint8_t minute = 0,
                       uint8_t second = 0) {
  ESPTime t{};
  t.year = year;
  t.month = month;
  t.day_of_month = day;
  t.hour = hour;
  t.minute = minute;
  t.second = second;
  t.recalc_timestamp_utc(false);
  return t.timestamp;
}

// EST5EDT,M3.2.0/2,M11.1.0/2: DST starts 2026-03-08 and ends 2026-11-01.
inline time::ParsedTimezone make_us_eastern() {
  time::ParsedTimezone tz{};
  tz.std_offset_seconds = 5 * 3600;
  tz.dst_offset_seconds = 4 * 3600;
  tz.dst_start.type = time::DSTRuleType::MONTH_WEEK_DAY;
  tz.dst_start.month = 3;
  tz.dst_start.week = 2;
  tz.dst_start.day_of_week = 0;
  tz.dst_start.time_seconds = 2 * 3600;
  tz.dst_end.type = time::DSTRuleType::MONTH_WEEK_DAY;
  tz.dst_end.month = 11;
  tz.dst_end.week = 1;
  tz.dst_end.day_of_week = 0;
  tz.dst_end.time_seconds = 2 * 3600;
  return tz;
}

// LHST-10:30LHDT-11,M10.1.0,M4.1.0: Lord Howe Island moves its clocks by 30 minutes, on 2026-10-04 at 02:00.
inline time::ParsedTimezone make_lord_howe() {
  time::ParsedTimezone tz{};
  tz.std_offset_seconds = -(10 * 3600 + 1800);
  tz.dst_offset_seconds = -11 * 3600;
  tz.dst_start.type = time::DSTRuleType::MONTH_WEEK_DAY;
  tz.dst_start.month = 10;
  tz.dst_start.week = 1;
  tz.dst_start.day_of_week = 0;
  tz.dst_start.time_seconds = 2 * 3600;
  tz.dst_end.type = time::DSTRuleType::MONTH_WEEK_DAY;
  tz.dst_end.month = 4;
  tz.dst_end.week = 1;
  tz.dst_end.day_of_week = 0;
  tz.dst_end.time_seconds = 2 * 3600;
  return tz;
}

// Unnamed sensors share one preference key, so a second instance created after
// the first one behaves like the same sensor after a reboot.
class PeriodDeltaTest : public ::testing::Test {
 protected:
  void SetUp() override {
    if (const char *prefdir = getenv("ESPHOME_PREFDIR"); prefdir != nullptr)
      this->saved_prefdir_ = prefdir;
    // Keep preferences away from the user's home directory, and start each test without any.
    const std::filesystem::path prefdir = std::filesystem::temp_directory_path() / "period_delta_test";
    std::filesystem::remove_all(prefdir);
    std::filesystem::create_directories(prefdir);
    setenv("ESPHOME_PREFDIR", prefdir.c_str(), 1);
#ifdef USE_HOST
    host::setup_preferences();
    // The backend is static, so it still holds the values an earlier test saved.
    global_preferences->reset();
#endif
    time::set_global_tz(time::ParsedTimezone{});
  }

  void TearDown() override {
    // Drop the timers of this test's sensors, which no longer exist once it returns.
    App.~Application();
    new (&App) Application();
    time::set_global_tz(time::ParsedTimezone{});
    if (this->saved_prefdir_.has_value()) {
      setenv("ESPHOME_PREFDIR", this->saved_prefdir_->c_str(), 1);
    } else {
      unsetenv("ESPHOME_PREFDIR");
    }
  }

  ESPTime local_(time_t epoch) { return ESPTime::from_epoch_local(epoch); }

  std::optional<std::string> saved_prefdir_;
  sensor::Sensor source_;
  FakeClock clock_;
};

}  // namespace esphome::period_delta::testing
