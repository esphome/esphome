#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

namespace esphome::mics_4514 {

class MICS4514Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSOR(carbon_monoxide)
  SUB_SENSOR(nitrogen_dioxide)
  SUB_SENSOR(methane)
  SUB_SENSOR(ethanol)
  SUB_SENSOR(hydrogen)
  SUB_SENSOR(ammonia)
  SUB_SENSOR(reducing_ratio)
  SUB_SENSOR(oxidizing_ratio)

 public:
  void setup() override;
  void dump_config() override;
  void update() override;
#ifdef USE_MICS_4514_PREFERENCES
  void on_shutdown() override;
#endif

#ifdef USE_MICS_4514_BASELINE
  void set_learning_time(uint32_t learning_time_ms) { this->learning_time_ms_ = learning_time_ms; }
#endif
#ifdef USE_MICS_4514_PREFERENCES
  /// Flash key of the stored baseline; 0 keeps the baseline in RAM only.
  void set_preference_key(uint32_t preference_key) { this->preference_key_ = preference_key; }
#endif

 protected:
  bool warmed_up_{false};
  bool initial_{true};

  float ox_calibration_{0};
  float red_calibration_{0};

#ifdef USE_MICS_4514_BASELINE
  /// Moves the baselines towards the latest readings. Does nothing when `learning_time` is not set.
  void track_baseline_(float red, float ox);

  uint32_t learning_time_ms_{0};
  uint32_t last_step_ms_{0};
#endif
#ifdef USE_MICS_4514_PREFERENCES
  static constexpr uint32_t STORE_INTERVAL_MS = 60 * 60 * 1000;

  void restore_baseline_();
  void save_baseline_();

  ESPPreferenceObject baseline_pref_;
  uint32_t preference_key_{0};
  RateLimiter<STORE_INTERVAL_MS> store_limit_;
#endif
};

}  // namespace esphome::mics_4514
