#pragma once

#include <cmath>
#include <cstdint>
#include <ctime>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/core/time.h"
#include "esphome/components/sensor/sensor.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

namespace esphome::period_delta {

enum PeriodDeltaPeriod : uint8_t {
  PERIOD_DELTA_PERIOD_HOURLY = 0,
  PERIOD_DELTA_PERIOD_DAILY,
  PERIOD_DELTA_PERIOD_WEEKLY,
  PERIOD_DELTA_PERIOD_MONTHLY,
  PERIOD_DELTA_PERIOD_YEARLY,
};

enum PeriodDeltaReport : uint8_t {
  /// The change so far in the running period, published with every source value.
  PERIOD_DELTA_REPORT_CURRENT = 0,
  /// The change over the last completed period, published once at each boundary.
  PERIOD_DELTA_REPORT_PREVIOUS,
};

/// Start of the local calendar period that contains `local`, as a UTC epoch. Weeks start on Monday.
time_t period_start(const ESPTime &local, PeriodDeltaPeriod period);
/// Start of the period that follows the one starting at `start`.
time_t next_period_start(time_t start, PeriodDeltaPeriod period);

/// What is kept across a reboot.
struct PeriodDeltaState {
  float total{0.0f};
  float last_source{NAN};
  float previous{NAN};
  /// Start of the period `total` belongs to, 0 when not yet known.
  uint32_t period_start{0};
};

class PeriodDeltaSensor : public sensor::Sensor, public Component {
 public:
  explicit PeriodDeltaSensor(sensor::Sensor *source) : source_(source) {}

  void setup() override;
  void dump_config() override;

#ifdef USE_TIME
  void set_period(time::RealTimeClock *clock, PeriodDeltaPeriod period) {
    this->clock_ = clock;
    this->period_ = period;
  }
#endif
  /// Use a fixed interval measured from boot instead of calendar periods.
  void set_fixed_interval(uint32_t interval_ms) { this->interval_ms_ = interval_ms; }
  void set_report(PeriodDeltaReport report) { this->report_ = report; }
  void set_restore(bool restore) { this->restore_ = restore; }
  /// Restart the running period from zero.
  void reset();

 protected:
  void process_(float value);
  /// Close the running period. `contiguous` is false when periods were missed, so the total is not for the last one.
  void end_period_(bool contiguous);
#ifdef USE_TIME
  void check_period_();
#endif
  void save_();

  sensor::Sensor *source_;
#ifdef USE_TIME
  time::RealTimeClock *clock_{nullptr};
#endif
  ESPPreferenceObject pref_;
  PeriodDeltaState state_{};
  uint32_t interval_ms_{0};
  PeriodDeltaPeriod period_{PERIOD_DELTA_PERIOD_DAILY};
  PeriodDeltaReport report_{PERIOD_DELTA_REPORT_CURRENT};
  bool restore_{true};
};

}  // namespace esphome::period_delta
