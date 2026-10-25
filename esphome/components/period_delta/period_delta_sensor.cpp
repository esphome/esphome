#include "period_delta_sensor.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include <algorithm>
#include <cinttypes>

namespace esphome::period_delta {

ESPHOME_LOG_TAG(TAG, "period_delta");

static constexpr uint32_t PERIOD_TIMER_ID = 0;
static constexpr time_t SECONDS_PER_HOUR = 60 * 60;
static constexpr time_t SECONDS_PER_DAY = 24 * SECONDS_PER_HOUR;
// Caps each wait so it fits a 32 bit millisecond timeout and clock drift is corrected at least daily.
static constexpr time_t MAX_WAIT_SECONDS = SECONDS_PER_DAY;
// A drop below this share of the previous value is a reset of the source total; a smaller drop is noise.
static constexpr float RESET_RATIO = 0.9f;

PROGMEM_STRING_TABLE(PeriodStrings, "hourly", "daily", "weekly", "monthly", "yearly");
PROGMEM_STRING_TABLE(ReportStrings, "current", "previous");

static time_t local_midnight(uint16_t year, uint8_t month, uint8_t day_of_month) {
  ESPTime date{};
  date.year = year;
  date.month = month;
  date.day_of_month = day_of_month;
  date.recalc_timestamp_local();
  return date.timestamp;
}

// Local midnight `days` after the date in `local`.
static time_t local_midnight_after(const ESPTime &local, int days) {
  ESPTime date{};
  date.year = local.year;
  date.month = local.month;
  date.day_of_month = local.day_of_month;
  // As UTC this is a whole number of days, so the calendar arithmetic is plain addition.
  date.recalc_timestamp_utc(false);
  const ESPTime shifted = ESPTime::from_epoch_utc(date.timestamp + days * SECONDS_PER_DAY);
  return local_midnight(shifted.year, shifted.month, shifted.day_of_month);
}

time_t period_start(const ESPTime &local, PeriodDeltaPeriod period) {
  switch (period) {
    case PERIOD_DELTA_PERIOD_HOURLY:
      return local.timestamp - local.minute * 60 - local.second;
    case PERIOD_DELTA_PERIOD_DAILY:
      return local_midnight(local.year, local.month, local.day_of_month);
    case PERIOD_DELTA_PERIOD_WEEKLY:
      // day_of_week is 1 for Sunday.
      return local_midnight_after(local, -((local.day_of_week + 5) % 7));
    case PERIOD_DELTA_PERIOD_MONTHLY:
      return local_midnight(local.year, local.month, 1);
    default:
      return local_midnight(local.year, 1, 1);
  }
}

time_t next_period_start(time_t start, PeriodDeltaPeriod period) {
  if (period == PERIOD_DELTA_PERIOD_HOURLY)
    return start + SECONDS_PER_HOUR;
  const ESPTime local = ESPTime::from_epoch_local(start);
  switch (period) {
    case PERIOD_DELTA_PERIOD_DAILY:
      return local_midnight_after(local, 1);
    case PERIOD_DELTA_PERIOD_WEEKLY:
      return local_midnight_after(local, 7);
    case PERIOD_DELTA_PERIOD_MONTHLY:
      if (local.month == 12)
        return local_midnight(local.year + 1, 1, 1);
      return local_midnight(local.year, local.month + 1, 1);
    default:
      return local_midnight(local.year + 1, 1, 1);
  }
}

void PeriodDeltaSensor::setup() {
  if (this->restore_) {
    this->pref_ = this->make_entity_preference<PeriodDeltaState>();
    this->pref_.load(&this->state_);
  }
  if (this->report_ == PERIOD_DELTA_REPORT_CURRENT) {
    this->publish_state(this->state_.total);
  } else if (!std::isnan(this->state_.previous)) {
    this->publish_state(this->state_.previous);
  }

#ifdef USE_TIME
  if (this->clock_ != nullptr) {
    this->check_period_();
    // A clock sync can move the time into another period.
    this->clock_->add_on_time_sync_callback([this]() { this->check_period_(); });
  } else
#endif
  {
    this->set_interval(PERIOD_TIMER_ID, this->interval_ms_, [this]() { this->end_period_(true); });
  }

  this->source_->add_on_state_callback([this](float value) { this->process_(value); });
  // The source may have published during its own setup(), before the callback was added.
  if (this->source_->has_state())
    this->process_(this->source_->state);
}

void PeriodDeltaSensor::dump_config() {
  LOG_SENSOR("", "Period Delta Sensor", this);
#ifdef USE_TIME
  if (this->clock_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Period: %s",
                  LOG_STR_ARG(PeriodStrings::get_log_str(this->period_, PeriodStrings::LAST_INDEX)));
  } else
#endif
  {
    ESP_LOGCONFIG(TAG, "  Interval: %" PRIu32 " ms", this->interval_ms_);
  }
  ESP_LOGCONFIG(TAG,
                "  Report: %s\n"
                "  Restore: %s",
                LOG_STR_ARG(ReportStrings::get_log_str(this->report_, ReportStrings::LAST_INDEX)),
                YESNO(this->restore_));
}

void PeriodDeltaSensor::reset() {
  this->state_.total = 0.0f;
  if (this->report_ == PERIOD_DELTA_REPORT_CURRENT)
    this->publish_state(0.0f);
  this->save_();
}

void PeriodDeltaSensor::process_(float value) {
  if (!std::isfinite(value))
    return;
  const float last = this->state_.last_source;
  if (std::isnan(last)) {
    this->state_.last_source = value;
  } else if (value >= last) {
    this->state_.total += value - last;
    this->state_.last_source = value;
  } else if (value < last * RESET_RATIO) {
    // The source started again from zero, so all of its new value is change.
    this->state_.total += value;
    this->state_.last_source = value;
  }
  // A small drop keeps the higher value, so the rise back to it is not counted twice.
  if (this->report_ == PERIOD_DELTA_REPORT_CURRENT)
    this->publish_state(this->state_.total);
  this->save_();
}

void PeriodDeltaSensor::end_period_(bool contiguous) {
  this->state_.previous = contiguous ? this->state_.total : NAN;
  this->state_.total = 0.0f;
  this->publish_state(this->report_ == PERIOD_DELTA_REPORT_CURRENT ? 0.0f : this->state_.previous);
  this->save_();
}

#ifdef USE_TIME
void PeriodDeltaSensor::check_period_() {
  const ESPTime now = this->clock_->now();
  if (!now.is_valid())
    return;
  const time_t start = period_start(now, this->period_);
  const uint32_t stored_start = this->state_.period_start;
  if (stored_start != static_cast<uint32_t>(start)) {
    this->state_.period_start = start;
    if (stored_start == 0) {
      // The first valid time: what was counted since boot belongs to this period.
      this->save_();
    } else {
      this->end_period_(next_period_start(stored_start, this->period_) == start);
    }
  }
  const time_t remaining = next_period_start(start, this->period_) - now.timestamp;
  const uint32_t wait_seconds = std::clamp<time_t>(remaining, 1, MAX_WAIT_SECONDS);
  this->set_timeout(PERIOD_TIMER_ID, wait_seconds * 1000, [this]() { this->check_period_(); });
}
#endif

void PeriodDeltaSensor::save_() {
  if (this->restore_)
    this->pref_.save(&this->state_);
}

}  // namespace esphome::period_delta
