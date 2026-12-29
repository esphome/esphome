#pragma once

#include <cmath>
#include <cstdint>
#include <ctime>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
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

/// What is kept across a reboot: saved with each source reading. Each record fits in 8 bytes, which ESP32
/// preferences hold without a heap allocation.
struct PeriodDeltaRunning {
  float total{0.0f};
  float last_source{NAN};
};

/// What is kept across a reboot: saved at each boundary.
struct PeriodDeltaPeriodState {
  float previous{NAN};
  /// Start of the period `total` belongs to, 0 when not yet known.
  uint32_t start{0};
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
  /// The source's change since its last reading, which becomes the new baseline.
  float take_change_(float value);
  /// Close the running period. `contiguous` is false when periods were missed, so the total is not for the last one.
  void end_period_(bool contiguous);
  /// Publish the restored state.
  void publish_();
#ifdef USE_TIME
  void check_period_();
  /// Settle the change counted since boot once the clock says whether the restored period is still running.
  void settle_boot_change_(bool same_period, bool contiguous);
#endif
  void save_running_();
  void save_period_();

  sensor::Sensor *source_;
#ifdef USE_TIME
  time::RealTimeClock *clock_{nullptr};
#endif
#ifdef USE_PERIOD_DELTA_PREFERENCES
  ESPPreferenceObject running_pref_;
  ESPPreferenceObject period_pref_;
#endif
  PeriodDeltaRunning running_{};
  PeriodDeltaPeriodState period_state_{};
  uint32_t interval_ms_{0};
#ifdef USE_TIME
  /// Start of the next period, 0 until the clock is valid.
  uint32_t next_start_{0};
  /// The source's first change after boot, from its last reading before the reboot
  float boot_gap_{0.0f};
  /// The source's later changes since boot
  float boot_change_{0.0f};
#endif
  PeriodDeltaPeriod period_{PERIOD_DELTA_PERIOD_DAILY};
  PeriodDeltaReport report_{PERIOD_DELTA_REPORT_CURRENT};
  bool restore_{true};
#ifdef USE_TIME
  /// A restored period waits for a valid time to learn whether it is still running.
  bool restored_pending_{false};
  bool boot_reading_seen_{false};
#endif
  /// The scheduler runs an interval first within seconds, so that run does not end the first period.
  bool interval_started_{false};
};

}  // namespace esphome::period_delta
