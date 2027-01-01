#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/tflite_micro_runtime/tflite_micro_runtime.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "forecast_history.h"

namespace esphome::tflite_forecast {

/// @brief Reads the model's output tensor of one temperature change per horizon.
class ForecastDecoder final : public tflite_output_processor::OutputDecoder {
 public:
  bool decode(TfLiteTensor *const *outputs, size_t count) override;

  /// The change, in deg C, of output @p index of the latest successful run.
  float change(size_t index) const { return this->changes_[index]; }

 protected:
  float changes_[HORIZON_COUNT]{};
};

/// @brief Records four signals and publishes the model's forecast of the room temperature every 15 minutes.
/// It only predicts: heating control and safety limits stay outside.
class TFLiteForecast final : public Component {
 public:
  void setup() override;
  void dump_config() override;

  void set_runtime(tflite_micro_runtime::TFLiteMicroHelper *runtime) { this->runtime_ = runtime; }
  void set_decoder(ForecastDecoder *decoder) { this->decoder_ = decoder; }
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
  void set_room_sensor(sensor::Sensor *sensor) { this->room_ = sensor; }
  void set_target_sensor(sensor::Sensor *sensor) { this->target_ = sensor; }
  void set_outdoor_sensor(sensor::Sensor *sensor) { this->outdoor_ = sensor; }
  void set_solar_sensor(sensor::Sensor *sensor) { this->solar_ = sensor; }
  void set_history_hours_sensor(sensor::Sensor *sensor) { this->history_hours_ = sensor; }
#ifdef USE_API
  /// Record nothing while no API client listens to states: Home Assistant sensors then hold old values.
  void set_require_api_connection(bool require) { this->require_api_connection_ = require; }
#endif
  void init_outputs(size_t count) { this->outputs_.init(count); }
  /// @param index   Model output, an index into HORIZON_HOURS.
  /// @param change  Publish the change itself instead of the temperature it leads to.
  void add_output(sensor::Sensor *sensor, uint8_t index, bool change) {
    this->outputs_.push_back({sensor, index, change});
  }

 protected:
  struct Output {
    sensor::Sensor *sensor;
    uint8_t index;
    bool change;
  };

  void sample_();
  void predict_();
  /// Log why there is no forecast, and mark the published ones as unknown.
  void withdraw_(const LogString *reason);
  /// Withdraw for a missing signal or clock, and warn once it has lasted more than a step.
  void unavailable_(const LogString *reason);
  /// The signal that has no value now.
  const LogString *missing_signal_() const;

  tflite_micro_runtime::TFLiteMicroHelper *runtime_{nullptr};
  ForecastDecoder *decoder_{nullptr};
  time::RealTimeClock *time_{nullptr};
  sensor::Sensor *room_{nullptr};
  sensor::Sensor *target_{nullptr};
  sensor::Sensor *outdoor_{nullptr};
  sensor::Sensor *solar_{nullptr};
  sensor::Sensor *history_hours_{nullptr};
  FixedVector<Output> outputs_;
  const LogString *last_reason_{nullptr};  // why there was no forecast last time
  ForecastHistory history_;
  float features_[FEATURE_COUNT]{};
  uint8_t samples_{0};
  uint8_t unavailable_steps_{0};  // forecasts in a row without a signal or the time, counted up to 2
  bool published_{false};
  bool api_missing_{false};  // the last sample was replaced by NaN because no API client was connected
#ifdef USE_API
  bool require_api_connection_{false};
#endif
};

}  // namespace esphome::tflite_forecast

#endif  // USE_TFLITE_MICRO_HELPER
