#pragma once

#ifdef USE_TIME_TIMEZONE

#include <cstdint>
#include <ctime>

#include "esphome/core/time_utc.h"

namespace esphome::time {

/// Type of DST transition rule
enum class DSTRuleType : uint8_t {
  NONE = 0,        ///< No DST rule (used to indicate no DST)
  MONTH_WEEK_DAY,  ///< M format: Mm.w.d (e.g., M3.2.0 = 2nd Sunday of March)
  JULIAN_NO_LEAP,  ///< J format: Jn (day 1-365, Feb 29 not counted)
  DAY_OF_YEAR,     ///< Plain number: n (day 0-365, Feb 29 counted in leap years)
};

/// Rule for DST transition (packed for 32-bit: 12 bytes)
struct DSTRule {
  int32_t time_seconds;  ///< Seconds after midnight (default 7200 = 2:00 AM)
  uint16_t day;          ///< Day of year (for JULIAN_NO_LEAP and DAY_OF_YEAR)
  DSTRuleType type;      ///< Type of rule
  uint8_t month;         ///< Month 1-12 (for MONTH_WEEK_DAY)
  uint8_t week;          ///< Week 1-5, 5 = last (for MONTH_WEEK_DAY)
  uint8_t day_of_week;   ///< Day 0-6, 0 = Sunday (for MONTH_WEEK_DAY)
};

/// Parsed POSIX timezone information (packed for 32-bit: 32 bytes)
struct ParsedTimezone {
  int32_t std_offset_seconds;  ///< Standard time offset from UTC in seconds (positive = west)
  int32_t dst_offset_seconds;  ///< DST offset from UTC in seconds
  DSTRule dst_start;           ///< When DST starts
  DSTRule dst_end;             ///< When DST ends

  /// Check if this timezone has DST rules
  bool has_dst() const { return this->dst_start.type != DSTRuleType::NONE; }
};

/// Format a POSIX offset as "+HHMM"/"-HHMM" into buf (must be >= 6 bytes).
void format_designation(int32_t posix_offset, char *buf, size_t buf_size);

/// Convert a UTC epoch to local time using the parsed timezone.
/// This replaces libc's localtime() to avoid scanf dependency.
/// @param utc_epoch Unix timestamp in UTC
/// @param tz The parsed timezone
/// @param[out] out_tm Output tm struct with local time
/// @return true on success
bool epoch_to_local_tm(time_t utc_epoch, const ParsedTimezone &tz, struct tm *out_tm);

/// Convert local wall-clock seconds (the local fields counted as if they were UTC) to a UTC epoch.
/// is_dst > 0 or 0 picks the daylight or standard offset, like tm_isdst for mktime(). Below 0 picks the valid
/// one: standard time in the repeated hour, and the skipped hour moves forward.
time_t local_to_utc(int64_t local, const ParsedTimezone &tz, int is_dst = -1);

/// libc mktime() for the parsed timezone: fields out of range carry over, tm is rewritten as the local time.
/// @return the UTC epoch, or -1 when the year is outside 0 to 65535
time_t local_tm_to_epoch(struct tm *tm, const ParsedTimezone &tz);

/// Set the global timezone used by epoch_to_local_tm() when called without a timezone.
/// This enables ESPTime::from_epoch_local() to work without libc's localtime().
void set_global_tz(const ParsedTimezone &tz);

/// Get the global timezone.
const ParsedTimezone &get_global_tz();

/// Check if a given UTC epoch falls within DST for the parsed timezone.
/// @param utc_epoch Unix timestamp in UTC
/// @param tz The parsed timezone
/// @return true if DST is in effect at the given time
bool is_in_dst(time_t utc_epoch, const ParsedTimezone &tz);

// Internal helper functions exposed for testing.

namespace internal {

// The UTC calendar math lives in core (esphome/core/time_utc.h)
using esphome::internal::date_to_seconds;
using esphome::internal::days_before_month;
using esphome::internal::days_in_month;
using esphome::internal::days_to_weekday;
using esphome::internal::days_to_year_start;
using esphome::internal::epoch_to_tm_utc;
using esphome::internal::epoch_in_range;
using esphome::internal::epoch_to_year;
using esphome::internal::is_leap_year;
using esphome::internal::SECONDS_PER_DAY;

/// Calculate the epoch timestamp for a DST transition in a given year.
/// @param year The year (e.g., 2026)
/// @param rule The DST rule (month, week, day_of_week, time)
/// @param base_offset_seconds The timezone offset to apply (std or dst depending on context)
/// @return Unix epoch timestamp of the transition
time_t calculate_dst_transition(int year, const DSTRule &rule, int32_t base_offset_seconds);

}  // namespace internal

}  // namespace esphome::time

#endif  // USE_TIME_TIMEZONE
