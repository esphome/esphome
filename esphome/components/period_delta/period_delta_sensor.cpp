#include "period_delta_sensor.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include <algorithm>
#include <cinttypes>

namespace esphome::period_delta {

ESPHOME_LOG_TAG(TAG, "period_delta");

static constexpr uint32_t PERIOD_TIMER_ID = 0;
#ifdef USE_PERIOD_DELTA_PREFERENCES
// Preference versions, so these records do not share a key with the sensor's own (on_value_range uses version 0)
static constexpr uint32_t RUNNING_PREF_VERSION = 0x50445231;  // "PDR1"
static constexpr uint32_t PERIOD_PREF_VERSION = 0x50445031;   // "PDP1"
#endif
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
#ifdef USE_PERIOD_DELTA_PREFERENCES
  if (this->restore_) {
    this->running_pref_ = this->make_entity_preference<PeriodDeltaRunning>(RUNNING_PREF_VERSION);
    this->running_pref_.load(&this->running_);
    this->period_pref_ = this->make_entity_preference<PeriodDeltaPeriodState>(PERIOD_PREF_VERSION);
    this->period_pref_.load(&this->period_state_);
  }
#endif

#ifdef USE_TIME
  if (this->clock_ != nullptr) {
    this->restored_pending_ = this->period_state_.start != 0;
    // A restored period is published once the clock says whether it is still running.
    if (!this->restored_pending_)
      this->publish_();
    this->check_period_();
    // A clock sync can move the time into another period.
    this->clock_->add_on_time_sync_callback([this]() { this->check_period_(); });
  } else
#endif
  {
    // Intervals are measured from boot, so a running total saved by an earlier boot belongs to none of them.
    this->running_ = PeriodDeltaRunning{};
    this->publish_();
    this->set_interval(PERIOD_TIMER_ID, this->interval_ms_, [this]() {
      if (this->interval_started_) {
        this->end_period_(true);
      } else {
        this->interval_started_ = true;
      }
    });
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
  this->running_.total = 0.0f;
  if (this->report_ == PERIOD_DELTA_REPORT_CURRENT)
    this->publish_state(0.0f);
  this->save_running_();
}

void PeriodDeltaSensor::publish_() {
  if (this->report_ == PERIOD_DELTA_REPORT_CURRENT) {
    this->publish_state(this->running_.total);
  } else if (!std::isnan(this->period_state_.previous)) {
    this->publish_state(this->period_state_.previous);
  }
}

float PeriodDeltaSensor::take_change_(float value) {
  const float last = this->running_.last_source;
  if (std::isnan(last) || value >= last) {
    this->running_.last_source = value;
    return std::isnan(last) ? 0.0f : value - last;
  }
  // A large drop of a positive total is the source starting again from zero, so all of its new value is change.
  if (last > 0.0f && value < last * RESET_RATIO) {
    this->running_.last_source = value;
    return value;
  }
  // A small drop keeps the higher value, so the rise back to it is not counted twice.
  return 0.0f;
}

void PeriodDeltaSensor::process_(float value) {
  if (!std::isfinite(value))
    return;
#ifdef USE_TIME
  if (this->clock_ != nullptr) {
    // A reading after a boundary belongs to the new period, even when the boundary's timer has not run yet.
    if (this->next_start_ != 0 && this->clock_->timestamp_now() >= static_cast<time_t>(this->next_start_))
      this->check_period_();
    if (this->restored_pending_) {
      (this->boot_reading_seen_ ? this->boot_change_ : this->boot_gap_) += this->take_change_(value);
      this->boot_reading_seen_ = true;
      return;
    }
  }
#endif
  this->running_.total += this->take_change_(value);
  if (this->report_ == PERIOD_DELTA_REPORT_CURRENT)
    this->publish_state(this->running_.total);
  this->save_running_();
}

void PeriodDeltaSensor::end_period_(bool contiguous) {
  this->period_state_.previous = contiguous ? this->running_.total : NAN;
  this->running_.total = 0.0f;
  this->publish_state(this->report_ == PERIOD_DELTA_REPORT_CURRENT ? 0.0f : this->period_state_.previous);
  this->save_running_();
  this->save_period_();
}

#ifdef USE_TIME
void PeriodDeltaSensor::check_period_() {
  const ESPTime now = this->clock_->now();
  if (!now.is_valid())
    return;
  const time_t start = period_start(now, this->period_);
  const uint32_t stored_start = this->period_state_.start;
  const bool same_period = stored_start == static_cast<uint32_t>(start);
  // A change of daylight saving time can move the next start, but not past the stored start's next period.
  const bool contiguous = stored_start != 0 && static_cast<uint32_t>(start) > stored_start &&
                          start <= next_period_start(stored_start, this->period_);
  // A clock set back over the boundary that started the stored period does not end that period.
  const bool stepped_back = stored_start != 0 && static_cast<uint32_t>(start) < stored_start &&
                            next_period_start(start, this->period_) == static_cast<time_t>(stored_start);
  if (!same_period && !stepped_back) {
    this->period_state_.start = start;
    if (stored_start == 0) {
      // The first valid time: what was counted since boot belongs to this period.
      this->save_period_();
    } else {
      this->end_period_(contiguous);
    }
  }
  if (this->restored_pending_)
    this->settle_boot_change_(same_period || stepped_back, contiguous);
  const time_t next = next_period_start(start, this->period_);
  this->next_start_ = next;
  const uint32_t wait_seconds = std::clamp<time_t>(next - now.timestamp, 1, MAX_WAIT_SECONDS);
  this->set_timeout(PERIOD_TIMER_ID, wait_seconds * 1000, [this]() { this->check_period_(); });
}

void PeriodDeltaSensor::settle_boot_change_(bool same_period, bool contiguous) {
  this->restored_pending_ = false;
  if (same_period || contiguous) {
    // The rise while the device was off is counted in this period, as it is without a reboot.
    this->running_.total += this->boot_gap_;
  } else if (!this->boot_reading_seen_) {
    // Whole periods were missed: the source's rise over them belongs to none of the periods reported.
    this->running_.last_source = NAN;
  }
  this->running_.total += this->boot_change_;
  this->boot_gap_ = 0.0f;
  this->boot_change_ = 0.0f;
  if (same_period) {
    this->publish_();
  } else if (this->report_ == PERIOD_DELTA_REPORT_CURRENT) {
    this->publish_state(this->running_.total);
  }
  this->save_running_();
}
#endif

void PeriodDeltaSensor::save_running_() {
#ifdef USE_PERIOD_DELTA_PREFERENCES
  if (this->restore_)
    this->running_pref_.save(&this->running_);
#endif
}

void PeriodDeltaSensor::save_period_() {
#ifdef USE_PERIOD_DELTA_PREFERENCES
  if (this->restore_)
    this->period_pref_.save(&this->period_state_);
#endif
}

}  // namespace esphome::period_delta
